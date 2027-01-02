/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * koyorid_x68k.c - Human68k Resident Character Device Driver (TTS) for Koyori-TTS Zero FM
 *
 * Usage:
 *   koyorid.x [-dev <name>] [-male] [-formant <pct>]   Install TSR driver (default device: TTS)
 *   koyorid.x -s                                       Show resident driver status
 *   koyorid.x -r                                       Uninstall resident driver & free RAM
 *
 * Once resident:
 *   echo 明日は仕事納めです > TTS
 *   echo @male > TTS
 *   echo @stop > TTS
 *
 * Architecture:
 *   - Dynamically links a Human68k character device header after the kernel NUL device.
 *   - Device WRITE runs in-memory awa-g2p + Koyori Zero decision tree (zero DOS re-entrancy!)
 *     and pushes compact 12-byte 10ms FM frames into a 1024-frame ring buffer (~10.2s queue).
 *   - YM2151 Timer-B ISR (CLKB=0xD9 -> 9.984ms = 100.16Hz via _iocs_opmintst) pops 1 frame
 *     per 10ms and writes directly to YM2151 I/O (0xE90001/0xE90003) at <2% CPU load!
 */
#include <stdint.h>
#include <stddef.h>

#ifdef __m68k__
#include <x68k/dos.h>
#include <x68k/iocs.h>
#endif

/* Minimal zero-libc memory/string primitives (saves ~55 KB of newlib bloat!) */
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    while (n--) *d++ = (uint8_t)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *p = (const uint8_t *)a;
    const uint8_t *q = (const uint8_t *)b;
    while (n--) {
        if (*p != *q) return (int)*p - (int)*q;
        p++; q++;
    }
    return 0;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static int k_strncmp(const char *a, const char *b, int n) {
    while (n-- > 0) {
        if (*a != *b) return (int)(uint8_t)*a - (int)(uint8_t)*b;
        if (!*a) return 0;
        a++; b++;
    }
    return 0;
}

static int k_atoi(const char *s) {
    int v = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v;
}

static int k_strlen(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

static void dos_puts(const char *s) {
#ifdef __m68k__
    _dos_print(s);
#else
    (void)s;
#endif
}

static void dos_put_u32(uint32_t v) {
    char buf[12];
    int i = 11;
    buf[i] = '\0';
    if (v == 0) {
        buf[--i] = '0';
    } else {
        while (v > 0 && i > 0) {
            uint32_t q = v / 10U;
            buf[--i] = (char)('0' + (v - q * 10U));
            v = q;
        }
    }
    dos_puts(&buf[i]);
}

#ifndef FLASH
#define FLASH
#endif
#define G2P_MAX_CP 256

#include "zero_voice.h"
#include "zero_phrase.h"
#include "zero_opm_lut.h"
#include "awa_g2p_sjis.h"

/* ==========================================================================
 * 1. Compact 10ms FM Frame Ring Buffer (1024 frames = 12 KB = 10.24s)
 * ========================================================================== */
#define FMQ_SIZE 1024
#define FMQ_MASK (FMQ_SIZE - 1)

typedef struct {
    uint16_t f0_hz;
    uint8_t  per_a;
    uint8_t  per_b;
    uint8_t  mix;
    uint8_t  v_avg;
    uint8_t  vf_peak;
    uint8_t  vf_nfrq;
    uint8_t  n_peak;
    uint8_t  n_nfrq;
    uint8_t  fmt_pct;
    uint8_t  flags; /* bit0: end-of-utterance */
} FmQueueFrame;

static FmQueueFrame g_fmq[FMQ_SIZE];
static volatile uint16_t g_fmq_head = 0; /* producer (device WRITE) */
static volatile uint16_t g_fmq_tail = 0; /* consumer (Timer-B ISR) */
static volatile uint8_t  g_opm_active = 0;
static volatile uint32_t g_total_utts = 0;
static volatile uint32_t g_total_ticks = 0;

static int g_formant_pct = 100;
static int g_pitch_pct   = 100;

/* Line input accumulator for character device WRITE */
static char g_line_buf[256];
static int  g_line_len = 0;

/* ==========================================================================
 * 2. Direct YM2151 Hardware I/O (ISR-safe, zero IOCS trap overhead)
 * ========================================================================== */
static uint8_t g_opm_cache[256];
static uint8_t g_opm_valid[256];

static inline void opm_hw_write_raw(uint8_t reg, uint8_t val) {
#ifdef __m68k__
    volatile uint8_t *opm_reg = (volatile uint8_t *)0xE90001UL;
    volatile uint8_t *opm_dat = (volatile uint8_t *)0xE90003UL;
    while (*opm_dat & 0x80) {}
    *opm_reg = reg;
    while (*opm_dat & 0x80) {}
    *opm_dat = val;
#else
    (void)reg; (void)val;
#endif
}

static inline void opm_hw_write(uint8_t reg, uint8_t val) {
    if (g_opm_valid[reg] && g_opm_cache[reg] == val) return;
    g_opm_valid[reg] = 1;
    g_opm_cache[reg] = val;
    opm_hw_write_raw(reg, val);
}

static inline void opm_hw_write_force(uint8_t reg, uint8_t val) {
    g_opm_valid[reg] = 1;
    g_opm_cache[reg] = val;
    opm_hw_write_raw(reg, val);
}

static inline uint8_t clamp_tl(int tl) {
    if (tl < 0) return 0;
    if (tl > 127) return 127;
    return (uint8_t)tl;
}

static void opm_init_ch_env(int ch, uint8_t rl_fb_con, uint8_t m_mul, uint8_t m1_tl, uint8_t m2_tl) {
    static const uint8_t SLOT_OFF[4] = { 0x00, 0x08, 0x10, 0x18 };
    int s;
    opm_hw_write_force((uint8_t)(0x20 + ch), rl_fb_con);
    for (s = 0; s < 4; s++) {
        uint8_t op = (uint8_t)(SLOT_OFF[s] + ch);
        uint8_t tl = (s == 0) ? m1_tl : (s == 1) ? m2_tl : 127;
        uint8_t mul = (s <= 1) ? m_mul : 1;
        opm_hw_write_force((uint8_t)(0x40 + op), mul);
        opm_hw_write_force((uint8_t)(0x60 + op), tl);
        opm_hw_write_force((uint8_t)(0x80 + op), 0x1F);
        opm_hw_write_force((uint8_t)(0xA0 + op), 0x00);
        opm_hw_write_force((uint8_t)(0xC0 + op), 0x00);
        opm_hw_write_force((uint8_t)(0xE0 + op), 0x0F);
    }
}

static void opm_voice_start(void) {
    static const uint8_t CH_LIST[7] = { 0, 1, 2, 3, 4, 5, 7 };
    int i;
    memset(g_opm_valid, 0, sizeof(g_opm_valid));
    opm_hw_write_force(0x0F, 0x00);
    for (i = 0; i < 7; i++) opm_hw_write_force(0x08, CH_LIST[i]);

    opm_init_ch_env(0, 0xC4, 1, 46, 36);
    opm_init_ch_env(1, 0xC4, 1, 46, 36);
    opm_init_ch_env(2, 0xC4, 1, 38, 38);
    opm_init_ch_env(3, 0xC7, 1, 127, 127);
    opm_init_ch_env(4, 0xC4, 0, 38, 38);
    opm_init_ch_env(5, 0xFC, 1, 16, 127);
    opm_hw_write_force(0x40 + 0x00 + 5, 1);
    opm_hw_write_force(0x40 + 0x10 + 5, 12);
    opm_init_ch_env(7, 0xC7, 1, 127, 127);
    opm_hw_write_force(0x0F, 0x9C);

    for (i = 0; i <= 5; i++) {
        opm_hw_write_force((uint8_t)(0x28 + i), 0x38);
        opm_hw_write_force((uint8_t)(0x30 + i), 0x00);
    }
    opm_hw_write_force(0x2F, 0x38);
    opm_hw_write_force(0x37, 0x00);

    opm_hw_write_force(0x08, 0x78 | 0);
    opm_hw_write_force(0x08, 0x78 | 1);
    opm_hw_write_force(0x08, 0x78 | 2);
    opm_hw_write_force(0x08, 0x40 | 3);
    opm_hw_write_force(0x08, 0x78 | 4);
    opm_hw_write_force(0x08, 0x78 | 5);
    opm_hw_write_force(0x08, 0x40 | 7);
    g_opm_active = 1;
}

static void opm_voice_stop(void) {
    static const uint8_t CH_LIST[7] = { 0, 1, 2, 3, 4, 5, 7 };
    static const uint8_t SLOT_OFF[4] = { 0x00, 0x08, 0x10, 0x18 };
    int i, s;
    for (i = 0; i < 7; i++) {
        uint8_t ch = CH_LIST[i];
        for (s = 0; s < 4; s++) opm_hw_write_force((uint8_t)(0x60 + SLOT_OFF[s] + ch), 127);
        opm_hw_write_force(0x08, ch);
    }
    opm_hw_write_force(0x0F, 0x00);
    g_opm_active = 0;
}

static inline void opm_set_formant_pair(int f_hz, int base_hz, int tl_common,
                                        uint8_t even_op, uint8_t odd_op) {
    int ratio_q8 = (int)(((int32_t)f_hz << 8) / base_hz);
    int mul_lo = ratio_q8 >> 8;
    int frac = ratio_q8 & 255;
    if (mul_lo < 1) { mul_lo = 1; frac = 0; }
    else if (mul_lo >= 15) { mul_lo = 15; frac = 0; }
    int mul_hi = (mul_lo < 15) ? (mul_lo + 1) : 15;

    int tl_lo = (frac < 255) ? (tl_common + (int)Z_OPM_GAIN_TL[255 - frac]) : 127;
    int tl_hi = (frac > 0)   ? (tl_common + (int)Z_OPM_GAIN_TL[frac])       : 127;

    int mul_even, tl_even, mul_odd, tl_odd;
    if ((mul_lo & 1) == 0) {
        mul_even = mul_lo; tl_even = tl_lo;
        mul_odd  = mul_hi; tl_odd  = tl_hi;
    } else {
        mul_odd  = mul_lo; tl_odd  = tl_lo;
        mul_even = mul_hi; tl_even = tl_hi;
    }
    opm_hw_write((uint8_t)(0x40 + even_op), (uint8_t)mul_even);
    opm_hw_write((uint8_t)(0x60 + even_op), clamp_tl(tl_even));
    opm_hw_write((uint8_t)(0x40 + odd_op),  (uint8_t)mul_odd);
    opm_hw_write((uint8_t)(0x60 + odd_op),  clamp_tl(tl_odd));
}

/* Called from YM2151 Timer-B ISR every 9.984ms */
static void opm_render_queued_frame(const FmQueueFrame *fr) {
    int f0_hz = (int)fr->f0_hz;
    if (f0_hz < 80) f0_hz = 80;
    else if (f0_hz > 590) f0_hz = 590;
    int kidx = (f0_hz - 80) >> 1;
    if (kidx > 255) kidx = 255;
    uint16_t kckf = Z_OPM_KCKF[kidx];
    uint8_t kc = (uint8_t)(kckf >> 8);
    uint8_t kf = (uint8_t)(kckf & 0xFF);
    uint8_t kc_oct = ((kc & 0x70) < 0x70) ? (uint8_t)(kc + 0x10) : kc;

    int v_avg = (int)fr->v_avg;
    int fmt = (int)fr->fmt_pct;
    if (v_avg > 3) {
        int w_b = (int)fr->mix;
        int w_a = 128 - w_b;
        const uint8_t *fa = Z_OPM_FORMANT[fr->per_a < Z_OPM_N_PER ? fr->per_a : 0];
        const uint8_t *fb = Z_OPM_FORMANT[fr->per_b < Z_OPM_N_PER ? fr->per_b : 0];
        int f_hz[4], f_tl[4], bw_tl[3];
        int k;
        for (k = 0; k < 3; k++) {
            f_hz[k]  = ((fa[k] * w_a + fb[k] * w_b + 64) >> 7) * 20;
            f_tl[k]  = (fa[4 + k] * w_a + fb[4 + k] * w_b + 64) >> 7;
            bw_tl[k] = (fa[8 + k] * w_a + fb[8 + k] * w_b + 64) >> 7;
        }
        f_hz[3] = ((fa[3] * w_a + fb[3] * w_b + 64) >> 7) * 25;
        f_tl[3] = (fa[7] * w_a + fb[7] * w_b + 64) >> 7;
        if (fmt != 100) {
            for (k = 0; k < 4; k++) f_hz[k] = (f_hz[k] * fmt) / 100;
        }
        int vg = v_avg + (v_avg << 1);
        if (vg > 255) vg = 255;
        int base_tl = (int)Z_OPM_GAIN_TL[vg] + 3;

        opm_hw_write(0x28, kc);     opm_hw_write(0x30, kf);
        opm_hw_write(0x29, kc);     opm_hw_write(0x31, kf);
        opm_hw_write(0x2A, kc);     opm_hw_write(0x32, kf);
        opm_hw_write(0x2B, kc);     opm_hw_write(0x33, kf);
        opm_hw_write(0x2C, kc_oct); opm_hw_write(0x34, kf);

        opm_hw_write(0x60 + 0x00 + 0, clamp_tl(bw_tl[0]));
        opm_hw_write(0x60 + 0x00 + 1, clamp_tl(bw_tl[0]));
        opm_hw_write(0x60 + 0x08 + 0, clamp_tl(bw_tl[1]));
        opm_hw_write(0x60 + 0x08 + 1, clamp_tl(bw_tl[1]));
        opm_hw_write(0x60 + 0x00 + 2, clamp_tl(bw_tl[2]));
        opm_hw_write(0x60 + 0x08 + 2, clamp_tl(bw_tl[2]));

        opm_set_formant_pair(f_hz[0], f0_hz,      base_tl + f_tl[0],     0x10 + 0, 0x10 + 1);
        opm_set_formant_pair(f_hz[1], f0_hz,      base_tl + f_tl[1],     0x18 + 0, 0x18 + 1);
        opm_set_formant_pair(f_hz[2], f0_hz,      base_tl + f_tl[2] + 2, 0x10 + 2, 0x18 + 2);
        opm_set_formant_pair(f_hz[3], f0_hz << 1, base_tl + f_tl[3] + 7, 0x10 + 4, 0x18 + 4);
        opm_hw_write(0x60 + 0x18 + 3, clamp_tl(base_tl + (fmt < 90 ? 8 : 11)));
    } else {
        opm_hw_write(0x60 + 0x10 + 0, 127);
        opm_hw_write(0x60 + 0x18 + 0, 127);
        opm_hw_write(0x60 + 0x10 + 1, 127);
        opm_hw_write(0x60 + 0x18 + 1, 127);
        opm_hw_write(0x60 + 0x10 + 2, 127);
        opm_hw_write(0x60 + 0x18 + 2, 127);
        opm_hw_write(0x60 + 0x18 + 3, 127);
        opm_hw_write(0x60 + 0x10 + 4, 127);
        opm_hw_write(0x60 + 0x18 + 4, 127);
    }

    if (fr->vf_peak > 4 && v_avg > 3) {
        int vfg = (int)fr->vf_peak << 2;
        if (vfg > 255) vfg = 255;
        uint8_t c1_mul = (fr->vf_nfrq >= 27) ? 14 : 11;
        opm_hw_write(0x2D, kc_oct);
        opm_hw_write(0x35, kf);
        opm_hw_write(0x40 + 0x10 + 5, c1_mul);
        opm_hw_write(0x60 + 0x10 + 5, clamp_tl((int)Z_OPM_GAIN_TL[vfg] + 24));
    } else {
        opm_hw_write(0x60 + 0x10 + 5, 127);
    }

    if (fr->n_peak > 0) {
        opm_hw_write(0x0F, (uint8_t)(0x80 | (fr->n_nfrq & 0x1F)));
        opm_hw_write(0x60 + 0x18 + 7, clamp_tl((int)Z_OPM_GAIN_TL[fr->n_peak] + 24));
    } else {
        opm_hw_write(0x60 + 0x18 + 7, 127);
    }
}

/* YM2151 Timer-B ISR body (called via asm wrapper registered with _iocs_opmintst) */
void koyorid_timerb_c(void) {
    /* Re-arm Timer-B IRQ flag (F-RESET B | IRQEN B | LOAD B = 0x2A) */
    opm_hw_write_raw(0x14, 0x2A);
    g_total_ticks++;

    uint16_t tail = g_fmq_tail;
    if (tail == g_fmq_head) {
        if (g_opm_active) opm_voice_stop();
        return;
    }
    if (!g_opm_active) opm_voice_start();

    const FmQueueFrame *fr = &g_fmq[tail];
    opm_render_queued_frame(fr);
    tail = (uint16_t)((tail + 1) & FMQ_MASK);
    g_fmq_tail = tail;

    if ((fr->flags & 1) && tail == g_fmq_head) {
        opm_voice_stop();
    }
}

#ifdef __m68k__
extern void koyorid_timerb_isr(void);
__asm__(
    ".text\n\t"
    ".even\n\t"
    ".globl koyorid_timerb_isr\n"
    "koyorid_timerb_isr:\n\t"
    "movem.l %d0-%d7/%a0-%a6, -(%sp)\n\t"
    "jsr koyorid_timerb_c\n\t"
    "movem.l (%sp)+, %d0-%d7/%a0-%a6\n\t"
    "rte\n\t"
);
#endif

/* ==========================================================================
 * 3. Koyori-TTS Zero FM-Only Frontend (Zero waveform tables, Zero DOS I/O)
 * ========================================================================== */
enum { Z_PAUSE = 3, Z_EOS = 255, Z_MASK = 63, Z_ACCENT = 64, Z_NUCLEUS = 128 };

static const uint8_t z_vowel[] = {4,15,33,9,23,1,26,0};
static const uint8_t z_row_c[] = {0,5,6,7,8,10,11,12,13,14,16,17,18,19,20,21,22,24,25,27,28,29,30,31,32,34,35,36};
static const uint8_t z_kana_rows[] = {
    7,0,7,1,7,2,7,3,7,4,88,48,89,49,90,50,91,51,92,52,
    168,216,177,81,170,218,171,219,172,220,184,32,25,81,6,194,218,187,35,188,
    36,120,121,122,123,124,64,8,136,65,9,137,42,10,138,67,11,139,68,12,
    140,104,105,106,107,108,7,208,7,210,7,212,152,153,154,155,156,7,200,7,
    7,4,5
};
static const uint8_t z_alphabet[] = {
    132,5,7,8,137,10,11,13,143,16,17,0,19,21,151,24,154,27,29,31,161,0,34,0,35,36
};
static const uint8_t z_palatal[] = {
    0,0,0,0,0,6,0,7,0,0,0,12,0,14,0,0,16,18,0,20,0,22,0,0,25,0,0,28,0,30,30,7,0,0,0,0,16
};

static uint8_t z_toks[384];
static uint16_t z_tok_pos, z_tok_len;
static const uint8_t *z_in_ptr;
static uint8_t z_ch, z_next_vowel, z_last_vowel, z_level;
static uint8_t z_context[2 * WINDOW + 1];
static int16_t z_pitch_q4;
static const uint8_t *z_previous;

/* 5-substep accumulator (2ms x 5 -> 10ms FmQueueFrame) */
static uint8_t  z_sub;
static int      z_v_acc, z_n_peak, z_vf_peak, z_lead;
static uint8_t  z_nfrq_peak, z_vf_nfrq;

static inline uint16_t z_word_at(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint8_t z_read_char(void) {
    uint8_t a = *z_in_ptr;
    if (a == 0) return 0;
    z_in_ptr++;
    if (a < 128) return (a >= 'A' && a <= 'Z') ? (uint8_t)(a + 32) : a;

    if ((a & 0xF0) == 0xE0 && (z_in_ptr[0] & 0xC0) == 0x80 && (z_in_ptr[1] & 0xC0) == 0x80) {
        uint8_t b = *z_in_ptr++;
        uint8_t c = *z_in_ptr++;
        uint16_t u = (uint16_t)(((uint16_t)(a & 15) << 12) | ((uint16_t)(b & 63) << 6) | (c & 63));
        if (u >= 0x30A1 && u <= 0x30F6) u = (uint16_t)(u - 0x60);
        if (u == 0x3094) u = 0x3076;
        else if (u == 0x3095) u = 0x304B;
        else if (u == 0x3096) u = 0x3051;
        if (u >= 0x3041 && u <= 0x3093) return (uint8_t)(128 + (u - 0x3041));
        if (u == 0x3001 || u == 0x3002 || u == 0xFF0C || u == 0xFF0E || u == 0xFF01 || u == 0xFF1F) return ',';
        if (u == 0x3000 || u == 0x30FB || u == 0xFF0F) return ' ';
        if (u == 0x30FC) return '-';
        if (u == 0x2193) return '^';
        return 127;
    }

    uint8_t c1 = *z_in_ptr;
    if (c1 == 0) return 127;
    z_in_ptr++;
    if (a == 0x82 && c1 >= 0x9F && c1 <= 0xF1) return (uint8_t)(128 + (c1 - 0x9F));
    if (a == 0x83 && c1 >= 0x40 && c1 <= 0x96 && c1 != 0x7F) {
        uint8_t idx = (uint8_t)((c1 >= 0x80) ? (c1 - 0x41) : (c1 - 0x40));
        if (idx == 83) idx = 53;
        else if (idx == 84) idx = 10;
        else if (idx == 85) idx = 16;
        if (idx <= 82) return (uint8_t)(128 + idx);
    }
    if (a == 0x81) {
        switch (c1) {
            case 0x40: case 0x45: case 0x5E: return ' ';
            case 0x41: case 0x42: case 0x43: case 0x44: case 0x48: case 0x49: return ',';
            case 0x5B: return '-';
            case 0xAB: return '^';
        }
    }
    return 127;
}

static inline uint8_t z_roman(uint8_t a) {
    return (a >= 'a' && a <= 'z') ? z_alphabet[a - 'a'] : 0;
}

static uint8_t z_read_text_token(void) {
    if (z_next_vowel) { uint8_t t = z_next_vowel; z_next_vowel = 0; return t; }
    if (!z_level) { z_ch = z_read_char(); z_level = 1; return Z_PAUSE; }
    while (z_ch == '|' || z_ch == ' ' || z_ch == '\'') {
        if (z_ch != '\'') z_level = 1;
        z_ch = z_read_char();
    }
    if (!z_ch) return Z_EOS;
    if (z_ch == ',' || z_ch == '.' || z_ch == '?' || z_ch == '!' || z_ch == '\n' || z_ch == '\r') {
        z_ch = z_read_char(); z_level = 1; return Z_PAUSE;
    }
    if (z_ch == '-' || z_ch == ':') {
        z_ch = z_read_char();
        uint8_t t = z_last_vowel;
        if (z_ch == '^') { z_ch = z_read_char(); t |= Z_NUCLEUS; }
        if (z_level == 2) t |= Z_ACCENT;
        if (t & Z_NUCLEUS) z_level = 3;
        return t;
    }
    if (z_ch >= 128) {
        uint8_t k = (uint8_t)(z_ch - 128);
        z_ch = z_read_char();
        if (k == 34) return 26; /* っ */
        if (k == 82) {          /* ん */
            uint8_t t = 1;
            if (z_ch == '^') { z_ch = z_read_char(); t |= Z_NUCLEUS; }
            if (z_level == 2) t |= Z_ACCENT;
            if (t & Z_NUCLEUS) z_level = 3;
            return t;
        }
        uint8_t info = z_kana_rows[k];
        uint8_t v = z_vowel[info & 7];
        uint8_t c = z_row_c[info >> 3];
        if (z_ch >= 128) {
            uint8_t nk = (uint8_t)(z_ch - 128);
            if (nk == 66 || nk == 68 || nk == 70) {
                z_ch = z_read_char();
                v = (nk == 66) ? 4 : (nk == 68) ? 33 : 23;
                if (z_palatal[c]) c = z_palatal[c];
            } else if (nk == 0 || nk == 2 || nk == 4 || nk == 6 || nk == 8) {
                z_ch = z_read_char();
                v = z_vowel[nk >> 1];
            }
        }
        z_last_vowel = v;
        if (z_ch == '^') { z_ch = z_read_char(); v |= Z_NUCLEUS; }
        if (z_level == 1) z_level = 2;
        else if (z_level == 2) v |= Z_ACCENT;
        if (v & Z_NUCLEUS) z_level = 3;
        if (c) { z_next_vowel = v; return c; }
        return v;
    }
    uint8_t r = z_roman(z_ch);
    if (!r) { z_ch = z_read_char(); return Z_PAUSE; }
    uint8_t c0 = z_ch;
    z_ch = z_read_char();
    if (r & 128) {
        uint8_t v = (uint8_t)(r & 127);
        z_last_vowel = v;
        if (z_ch == '^') { z_ch = z_read_char(); v |= Z_NUCLEUS; }
        if (z_level == 1) z_level = 2;
        else if (z_level == 2) v |= Z_ACCENT;
        if (v & Z_NUCLEUS) z_level = 3;
        return v;
    }
    if (c0 == 'n' && (z_ch == 'n' || z_ch == '\'' || !(z_roman(z_ch) & 128))) {
        if (z_ch == 'n' || z_ch == '\'') z_ch = z_read_char();
        uint8_t t = 1;
        if (z_ch == '^') { z_ch = z_read_char(); t |= Z_NUCLEUS; }
        if (z_level == 2) t |= Z_ACCENT;
        if (t & Z_NUCLEUS) z_level = 3;
        return t;
    }
    if (z_ch == c0 && c0 != 'n') { return 26; }
    if (c0 == 's' && z_ch == 'h') { z_ch = z_read_char(); r = 30; }
    else if (c0 == 'c' && z_ch == 'h') { z_ch = z_read_char(); r = 7; }
    else if (c0 == 't' && z_ch == 's') { z_ch = z_read_char(); r = 32; }
    else if (z_ch == 'y' && z_palatal[r]) { z_ch = z_read_char(); r = z_palatal[r]; }
    return r;
}

static int z_parse_text(const char *s) {
    z_in_ptr = (const uint8_t *)s;
    z_ch = 0; z_next_vowel = 0; z_last_vowel = 4; z_level = 0;
    z_tok_len = 0; z_tok_pos = 0;
    while (z_tok_len < 382) {
        uint8_t t = z_read_text_token();
        z_toks[z_tok_len++] = t;
        if (t == Z_EOS) return 1;
    }
    z_toks[z_tok_len++] = Z_EOS;
    return 1;
}

static const uint8_t *z_select_leaf(uint8_t l, uint8_t p, uint8_t r) {
    const uint8_t *a = nodes + z_word_at(root + 2 * p);
    for (;;) {
        uint8_t q = *a++, yes;
        if (q == 255) return a;
        if (q < 74) yes = (q < 37) ? (l == q) : (r == q - 37);
        else yes = (uint8_t)((flags[(q < 82) ? l : r] & (1U << ((q - 74) & 7))) != 0);
        if (yes) a += z_word_at(a);
        a += 2;
    }
}

static void z_push_2ms(const uint8_t *a, const uint8_t *b, uint8_t mix, int16_t pitch_q4) {
    int ga_v = ((int)a[2] * (128 - mix) + 64) >> 7;
    int gb_v = ((int)b[2] * mix + 64) >> 7;
    int ga_n = ((int)a[3] * (128 - mix) + 64) >> 7;
    int gb_n = ((int)b[3] * mix + 64) >> 7;
    int v_sum = ga_v + gb_v;
    int n_sum = ga_n + gb_n;
    if (z_lead && v_sum == 0 && n_sum == 0) return;
    z_lead = 0;

    z_v_acc += v_sum;
    uint8_t cur_nfrq = (ga_n >= gb_n)
        ? Z_OPM_NFRQ[a[1] < Z_OPM_N_APER ? a[1] : 0]
        : Z_OPM_NFRQ[b[1] < Z_OPM_N_APER ? b[1] : 0];
    if (n_sum > 16 && n_sum > v_sum) {
        int net_n = n_sum - v_sum;
        if (net_n > z_n_peak) { z_n_peak = net_n; z_nfrq_peak = cur_nfrq; }
    }
    if (v_sum > 4 && n_sum > 14 && (n_sum << 1) > v_sum) {
        int vf = n_sum - (v_sum >> 1);
        if (vf > z_vf_peak) { z_vf_peak = vf; z_vf_nfrq = cur_nfrq; }
    }

    z_sub++;
    if (z_sub < 5) return;
    z_sub = 0;

    uint16_t head = g_fmq_head;
    uint16_t next = (uint16_t)((head + 1) & FMQ_MASK);
    if (next == g_fmq_tail) {
        /* Queue full: drop frame safely without blocking inside DOS WRITE */
        z_v_acc = 0; z_n_peak = 0; z_vf_peak = 0;
        return;
    }
    int f0_hz = (int)(((uint32_t)pitch_q4 * 125UL + 512UL) >> 10);
    if (g_pitch_pct != 100) f0_hz = (f0_hz * g_pitch_pct) / 100;
    if (f0_hz < 80) f0_hz = 80;
    else if (f0_hz > 590) f0_hz = 590;

    FmQueueFrame *fr = &g_fmq[head];
    fr->f0_hz   = (uint16_t)f0_hz;
    fr->per_a   = a[0];
    fr->per_b   = b[0];
    fr->mix     = mix;
    fr->v_avg   = (uint8_t)((z_v_acc + 2) / 5);
    fr->vf_peak = (uint8_t)(z_vf_peak > 255 ? 255 : z_vf_peak);
    fr->vf_nfrq = z_vf_nfrq;
    fr->n_peak  = (uint8_t)(z_n_peak > 255 ? 255 : z_n_peak);
    fr->n_nfrq  = z_nfrq_peak;
    fr->fmt_pct = (uint8_t)g_formant_pct;
    fr->flags   = 0;
    g_fmq_head  = next;

    z_v_acc = 0; z_n_peak = 0; z_vf_peak = 0;
}

static int z_speed_pct = 100; /* Speech speed scale 50..400% */

static void z_speak_phone_fm(void) {
    uint8_t p = z_context[WINDOW] & Z_MASK;
    const uint8_t *leaf = z_select_leaf(z_context[WINDOW - 1] & Z_MASK, p, z_context[WINDOW + 1] & Z_MASK);
    int16_t begin = leaf[1], end = leaf[2], dur = 0;
    uint8_t pattern = 0;
    uint8_t lo = WINDOW, hi = WINDOW, j;
    while (lo && (z_context[lo] & Z_MASK) != Z_PAUSE) --lo;
    while (hi < 2 * WINDOW && (z_context[hi] & Z_MASK) != Z_PAUSE) ++hi;
    for (j = 0; j <= 2 * WINDOW; ++j) {
        uint8_t tok = z_context[j];
        uint8_t kind = (j < lo || j > hi || (tok & Z_MASK) == Z_PAUSE) ? 0 :
                       (tok & Z_NUCLEUS) ? 3 : (tok & Z_ACCENT) ? 2 : 1;
        if (PHR_POS(j)) pattern = (uint8_t)((pattern << 2) | kind);
        const uint8_t *w = prosody + j * 12 + 3 * kind;
        begin += (int8_t)w[0];
        end   += (int8_t)w[1];
        dur   += (int8_t)w[2];
    }
    pattern = (uint8_t)(pattern - ((pattern >> 2) & 60));
    int8_t delta = phrase_delta[pattern];
    begin += delta;
    end   += delta;
    if (dur < -28) dur = -28;
    if (dur > 36)  dur = 36;
    int16_t len = (int16_t)(((int16_t)leaf[0] * (64 + dur) + 32) >> 6);
    if (z_speed_pct != 100) {
        len = (int16_t)(((int32_t)len * 100 + (z_speed_pct >> 1)) / z_speed_pct);
    }
    if (len < 4)   len = 4;
    if (len > 240) len = 240;
    leaf += 3;

    uint16_t inc = (uint16_t)((KNOTS * 8192U) / (uint16_t)len);
    uint16_t pos = (uint16_t)(inc >> 1);
    int32_t target_q8 = (int32_t)begin << 8;
    int16_t step_q8 = (int16_t)(((int16_t)(end - begin) << 8) / len);
    uint8_t i;
    for (i = 0; i < (uint8_t)len; ++i, pos = (uint16_t)(pos + inc), target_q8 += step_q8) {
        int16_t target = (int16_t)(target_q8 >> 8);
        if (target < 80)  target = 80;
        if (target > 239) target = 239;
        z_pitch_q4 = (int16_t)(z_pitch_q4 + (((target << 4) - z_pitch_q4 + 4) >> 3));
        int16_t t = (int16_t)((pos >> 6) - 64);
        if (t > (KNOTS - 1) * 128) t = (KNOTS - 1) * 128;
        uint8_t index = (t < 0) ? 0 : (uint8_t)(t >> 7);
        const uint8_t *a = leaf + index * 4;
        const uint8_t *b = (t & 127) ? (a + 4) : a;
        if (t < 0) {
            b = a;
            if (z_previous) a = z_previous;
        }
        z_push_2ms(a, b, (uint8_t)(t & 127), z_pitch_q4);
    }
    z_previous = leaf + 4 * (KNOTS - 1);
}

static uint8_t z_next_phone(uint8_t *finished) {
    if (*finished || z_tok_pos >= z_tok_len) return Z_PAUSE;
    uint8_t token = z_toks[z_tok_pos++];
    if ((token & Z_MASK) > 36) { *finished = 1; return Z_PAUSE; }
    if ((token & Z_MASK) == 0 || (token & Z_MASK) == 2) {
        token = (uint8_t)(token + (((token & Z_MASK) == 0) ? 15 : 31));
    }
    return token;
}

static int should_use_awa_g2p(const char *text) {
    const uint8_t *s = (const uint8_t *)text;
    int has_kana = 0, has_alpha = 0, has_upper = 0, has_non_romaji = 0, has_accent = 0;
    while (*s) {
        uint8_t c = s[0];
        if (c < 0x80) {
            if (c >= '0' && c <= '9') return 1;
            if (c == '^') has_accent = 1;
            else if (c >= 'A' && c <= 'Z') { has_alpha = 1; has_upper = 1; }
            else if (c >= 'a' && c <= 'z') {
                has_alpha = 1;
                if (c == 'l' || c == 'v' || c == 'q' || c == 'x') has_non_romaji = 1;
            }
            s++;
            continue;
        }
        if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
            uint16_t u = (uint16_t)(((uint16_t)(c & 15) << 12) | ((uint16_t)(s[1] & 63) << 6) | (s[2] & 63));
            if ((u >= 0x4E00 && u <= 0x9FFF) || u == 0x3005 || (u >= 0xFF10 && u <= 0xFF5A)) return 1;
            if (u >= 0x3041 && u <= 0x30FA) has_kana = 1;
            s += 3;
            continue;
        }
        uint8_t c1 = s[1];
        if (!c1) break;
        if ((c >= 0x88 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) return 1;
        if (c == 0x82 && c1 >= 0x4F && c1 <= 0x9A) return 1;
        if ((c == 0x82 && c1 >= 0x9F && c1 <= 0xF1) || (c == 0x83 && c1 >= 0x40 && c1 <= 0x96)) has_kana = 1;
        s += 2;
    }
    if (has_kana && has_alpha) return 1;
    if (has_alpha && !has_accent && (has_upper || has_non_romaji)) return 1;
    return 0;
}

static int g2p_to_koyori_utf8(const char *input, char *out, int max_out, int force_g2p) {
    static uint32_t cp[G2P_MAX_CP];
    int n = awa_g2p_convert_cp_ex(input, cp, G2P_MAX_CP, force_g2p);
    int i, pos = 0;
    int has_kana = 0, has_acc = 0, last_was_kana = 0;

    for (i = 0; i < n && pos < max_out - 4; i++) {
        uint32_t u = cp[i];
        if (u >= 0x30A1u && u <= 0x30F6u) u -= 0x60u;
        if (u >= 0x3041u && u <= 0x3096u) {
            out[pos++] = (char)(0xE0u | (u >> 12));
            out[pos++] = (char)(0x80u | ((u >> 6) & 0x3Fu));
            out[pos++] = (char)(0x80u | (u & 0x3Fu));
            has_kana = 1;
            last_was_kana = 1;
        } else if (u == 0x30FCu) {
            if (last_was_kana) out[pos++] = '-';
        } else if (u == '\'' || u == '^' || u == 0x2193u) {
            if (has_kana && !has_acc) {
                out[pos++] = '^';
                has_acc = 1;
            }
            last_was_kana = 0;
        } else if (u == '/' || u == ' ' || u == 0x3000u || u == 0x30FBu) {
            out[pos++] = ' ';
            has_kana = 0; has_acc = 0; last_was_kana = 0;
        } else if (u == 0x3001u || u == ',' || u == '_' || u == 0xFF0Cu) {
            out[pos++] = ',';
            has_kana = 0; has_acc = 0; last_was_kana = 0;
        } else if (u == 0x3002u || u == '.' || u == '!' || u == 0xFF01u || u == 0xFF0Eu) {
            out[pos++] = '.';
            has_kana = 0; has_acc = 0; last_was_kana = 0;
        } else if (u == '?' || u == 0xFF1Fu) {
            out[pos++] = '?';
            has_kana = 0; has_acc = 0; last_was_kana = 0;
        }
    }
    out[pos] = '\0';
    return pos;
}

static void koyorid_enqueue_line(const char *line) {
    while (*line == ' ' || *line == '\t') line++;
    if (!*line) return;

    /* Inline control commands */
    if (line[0] == '@') {
        if (k_strncmp(line, "@male", 5) == 0) { g_formant_pct = 80; g_pitch_pct = 55; return; }
        if (k_strncmp(line, "@female", 7) == 0) { g_formant_pct = 100; g_pitch_pct = 100; return; }
        if (k_strncmp(line, "@stop", 5) == 0) {
            g_fmq_head = g_fmq_tail;
            return;
        }
        if (k_strncmp(line, "@fmt", 4) == 0) {
            const char *p = line + 4;
            while (*p == ' ' || *p == '\t') p++;
            int v = k_atoi(p);
            if (v >= 50 && v <= 150) g_formant_pct = v;
            return;
        }
    }

    static char g2p_utf8[384];
    const char *src = line;
    if (should_use_awa_g2p(line)) {
        g2p_to_koyori_utf8(line, g2p_utf8, (int)sizeof(g2p_utf8), 1);
        src = g2p_utf8;
    }
    if (!z_parse_text(src)) return;

    z_pitch_q4 = 154 * 16;
    z_previous = NULL;
    z_sub = 0; z_v_acc = 0; z_n_peak = 0; z_vf_peak = 0; z_lead = 1;
    z_nfrq_peak = 26; z_vf_nfrq = 24;

    uint8_t j, pending = 0, finished = 0;
    for (j = 0; j < WINDOW; ++j) z_context[j] = Z_PAUSE;
    for (j = WINDOW; j <= 2 * WINDOW; ++j) {
        z_context[j] = z_next_phone(&finished);
        if (!finished) pending++;
    }
    while (pending) {
        z_speak_phone_fm();
        for (j = 0; j < 2 * WINDOW; ++j) z_context[j] = z_context[j + 1];
        z_context[2 * WINDOW] = z_next_phone(&finished);
        if (finished) pending--;
    }
    /* Mark last queued frame as end-of-utterance so OPM mutes cleanly when idle */
    if (g_fmq_head != g_fmq_tail) {
        g_fmq[(g_fmq_head - 1) & FMQ_MASK].flags |= 1;
        g_total_utts++;
    }
}

/* ==========================================================================
 * 4. Human68k Character Device Header + Strategy / Interrupt Stub
 * ========================================================================== */
#define KOYORID_MAGIC 0x4B595244UL /* "KYRD" */

typedef struct __attribute__((packed)) {
    uint32_t next_dev;
    uint16_t attr;
    uint32_t strategy;
    uint32_t interrupt;
    char     name[8];
} HumanDevHdr;

typedef struct __attribute__((packed)) {
    HumanDevHdr hdr;
    uint32_t    magic;
    uint32_t    psp_addr;
    uint32_t    res_bytes;
    volatile uint16_t *p_head;
    volatile uint16_t *p_tail;
    volatile uint32_t *p_utts;
    volatile uint32_t *p_ticks;
    int               *p_fmt_pct;
    int               *p_pitch_pct;
    void             (*p_stop_fn)(void);
    int8_t             trap_no;      /* 0..7, or -1 if disabled */
    uint8_t            pad_align;
    uint32_t           old_trap_vec;
    void              *trap_entry;
} KoyoriDevBlock;

typedef struct __attribute__((packed)) {
    uint8_t  len;
    uint8_t  unit;
    uint8_t  cmd;
    uint8_t  err_lo;
    uint8_t  err_hi;
    uint8_t  reserved[8];
    uint8_t  media;
    uint32_t buf_addr;
    uint32_t count;
} HumanReqHdr;

HumanReqHdr *g_req_hdr = NULL;

static void koyorid_dev_flush_line(void) {
    if (g_line_len > 0) {
        g_line_buf[g_line_len] = '\0';
        koyorid_enqueue_line(g_line_buf);
        g_line_len = 0;
    }
}

void koyorid_dev_interrupt_c(void) {
    HumanReqHdr *req = g_req_hdr;
    if (!req) return;
    req->err_lo = 0;
    req->err_hi = 0;

    switch (req->cmd) {
        case 0x08: /* OUTPUT */
        case 0x09: /* OUTPUT WITH VERIFY */ {
            const uint8_t *src = (const uint8_t *)req->buf_addr;
            uint32_t n = req->count;
            uint32_t i;
            for (i = 0; i < n; i++) {
                uint8_t c = src[i];
                if (c == '\r' || c == '\n' || c == 0x1A) {
                    koyorid_dev_flush_line();
                } else if (g_line_len < (int)sizeof(g_line_buf) - 1) {
                    g_line_buf[g_line_len++] = (char)c;
                }
            }
            break;
        }
        case 0x0A: /* OUTPUT STATUS (always ready) */
        case 0x0B: /* OUTPUT FLUSH */
        case 0x0D: /* OPEN */
            break;
        case 0x0E: /* CLOSE */
            koyorid_dev_flush_line();
            break;
        default:
            break;
    }
}

#ifdef __m68k__
extern void koyorid_dev_strategy(void);
extern void koyorid_dev_interrupt(void);
__asm__(
    ".text\n\t"
    ".even\n\t"
    ".globl koyorid_dev_strategy\n"
    "koyorid_dev_strategy:\n\t"
    "move.l %a5, g_req_hdr\n\t"
    "rts\n\t"
    ".even\n\t"
    ".globl koyorid_dev_interrupt\n"
    "koyorid_dev_interrupt:\n\t"
    "movem.l %d0-%d7/%a0-%a6, -(%sp)\n\t"
    "jsr koyorid_dev_interrupt_c\n\t"
    "movem.l (%sp)+, %d0-%d7/%a0-%a6\n\t"
    "rts\n\t"
);
#endif

static void koyorid_shutdown_hw(void) {
#ifdef __m68k__
    opm_hw_write_raw(0x14, 0x30); /* stop Timer-A/B & clear flags */
    _iocs_opmintst(0);
    opm_voice_stop();
    g_fmq_head = g_fmq_tail;
#endif
}

/* ==========================================================================
 * 4b. External App TRAP API (default TRAP #6, signature "KOYORID\0" at -8)
 *   d0.w = function:
 *     0x00 VERSION   -> d0 = 0x00000400 (v0.4)
 *     0x01 SPEAK     -> a1 = NUL-terminated text; returns queued frames
 *     0x02 STOP      -> stop & flush queue; returns 0
 *     0x03 STATUS    -> returns queued frames (0 = idle, >0 = speaking, 10ms/frame)
 *     0x04 SET_VOICE -> d1 = formant% (50..150, 0=keep, -1=male, -2=female),
 *                       d2 = pitch%   (40..150, 0=keep); returns (fmt<<16)|pitch
 *     0x05 GET_UTTS  -> returns total utterances spoken
 *     0x06 GET_VOICE -> returns (formant_pct << 16) | pitch_pct
 * ========================================================================== */
#define KOYORID_API_VERSION 0x00000100UL /* API v1.0 */

uint32_t koyorid_trap_dispatch(uint32_t fn, const char *str_a1, int32_t d1, int32_t d2) {
    switch (fn & 0xFFFFU) {
        case 0x00:
            return KOYORID_API_VERSION;
        case 0x01:
            if (str_a1 && *str_a1) koyorid_enqueue_line(str_a1);
            return (uint32_t)((g_fmq_head - g_fmq_tail) & FMQ_MASK);
        case 0x02:
            g_fmq_head = g_fmq_tail;
            return 0;
        case 0x03:
            return (uint32_t)((g_fmq_head - g_fmq_tail) & FMQ_MASK);
        case 0x04:
            if (d1 == -1) {
                g_formant_pct = 80; g_pitch_pct = 55;
            } else if (d1 == -2) {
                g_formant_pct = 100; g_pitch_pct = 100;
            } else {
                if (d1 >= 50 && d1 <= 150) g_formant_pct = (int)d1;
                if (d2 >= 40 && d2 <= 150) g_pitch_pct   = (int)d2;
            }
            return ((uint32_t)g_formant_pct << 16) | (uint32_t)(g_pitch_pct & 0xFFFF);
        case 0x05:
            return g_total_utts;
        case 0x06:
            return ((uint32_t)g_formant_pct << 16) | (uint32_t)(g_pitch_pct & 0xFFFF);
        default:
            return 0xFFFFFFFFUL;
    }
}

#ifdef __m68k__
extern void koyorid_trap_entry(void);
__asm__(
    ".text\n\t"
    ".even\n\t"
    ".ascii \"KOYORID\\0\"\n\t"
    ".globl koyorid_trap_entry\n"
    "koyorid_trap_entry:\n\t"
    "movem.l %d1-%d7/%a0-%a6, -(%sp)\n\t"
    "move.l  %d2, -(%sp)\n\t"
    "move.l  %d1, -(%sp)\n\t"
    "move.l  %a1, -(%sp)\n\t"
    "move.l  %d0, -(%sp)\n\t"
    "jsr     koyorid_trap_dispatch\n\t"
    "lea     16(%sp), %sp\n\t"
    "movem.l (%sp)+, %d1-%d7/%a0-%a6\n\t"
    "rte\n\t"
);
#endif

static KoyoriDevBlock g_dev_blk;

/* ==========================================================================
 * 5. Client-Side On-Disk DIC.DAT Reader (Human68k DOS I/O, Zero Resident RAM)
 * ========================================================================== */
#ifdef __m68k__
#define KDIC_CACHE_SZ 1024

typedef struct {
    int      fd;
    uint32_t n_words;
    uint32_t n_kanji;
    uint32_t off_word_offs;
    uint32_t off_word_pool;
    uint32_t off_kanji_ent;
    uint32_t off_kanji_pool;
    uint32_t file_sz;
    uint32_t first_idx[257];
    uint8_t  cbuf[2][KDIC_CACHE_SZ];
    uint32_t cbase[2];
    uint32_t clen[2];
} DosFastDic;

static inline uint16_t kdic_be16(const uint8_t *p) { return *(const uint16_t *)p; }
static inline uint32_t kdic_be32(const uint8_t *p) { return *(const uint32_t *)p; }

static int kdic_read_cached(DosFastDic *d, int slot, uint32_t off, uint8_t *dst, uint32_t len) {
    if (off + len > d->file_sz) return 0;
    if (off >= d->cbase[slot] && (off + len) <= (d->cbase[slot] + d->clen[slot])) {
        memcpy(dst, d->cbuf[slot] + (off - d->cbase[slot]), (size_t)len);
        return 1;
    }
    uint32_t base = off & ~511UL;
    if ((off + len) > (base + KDIC_CACHE_SZ)) base = off;
    uint32_t to_read = d->file_sz - base;
    if (to_read > KDIC_CACHE_SZ) to_read = KDIC_CACHE_SZ;
    if (_dos_seek(d->fd, (int)base, 0) < 0) return 0;
    int got = _dos_read(d->fd, (char *)d->cbuf[slot], (int)to_read);
    if (got <= 0) return 0;
    d->cbase[slot] = base;
    d->clen[slot]  = (uint32_t)got;
    if ((off - base) + len > (uint32_t)got) return 0;
    memcpy(dst, d->cbuf[slot] + (off - base), (size_t)len);
    return 1;
}

static DosFastDic *kdic_open(const char *path) {
    int fd = _dos_open(path, 0);
    if (fd < 0) return NULL;
    long sz = _dos_seek(fd, 0, 2);
    if (sz < 20 + 257 * 4 || _dos_seek(fd, 0, 0) < 0) {
        _dos_close(fd);
        return NULL;
    }
    uint8_t hdr[20];
    if (_dos_read(fd, (char *)hdr, 20) != 20 || memcmp(hdr, "KDIC", 4) != 0) {
        _dos_close(fd);
        return NULL;
    }
    void *mem = _dos_malloc((int)sizeof(DosFastDic));
    if ((uint32_t)mem >= 0x81000000UL) {
        _dos_close(fd);
        return NULL;
    }
    DosFastDic *d = (DosFastDic *)mem;
    if (_dos_read(fd, (char *)d->first_idx, 257 * 4) != 257 * 4) {
        _dos_mfree(d);
        _dos_close(fd);
        return NULL;
    }
    uint32_t n_words  = kdic_be32(hdr + 4);
    uint32_t n_kanji  = kdic_be32(hdr + 8);
    uint32_t wpool_sz = kdic_be32(hdr + 12);
    uint32_t kpool_sz = kdic_be32(hdr + 16);
    uint32_t off = 20 + 257 * 4;
    d->off_word_offs  = off; off += n_words * 4;
    d->off_word_pool  = off; off += wpool_sz;
    d->off_kanji_ent  = off; off += n_kanji * 4;
    d->off_kanji_pool = off; off += kpool_sz;
    if ((long)off > sz) {
        _dos_mfree(d);
        _dos_close(fd);
        return NULL;
    }
    d->fd      = fd;
    d->n_words = n_words;
    d->n_kanji = n_kanji;
    d->file_sz = (uint32_t)sz;
    d->cbase[0] = d->cbase[1] = 0;
    d->clen[0]  = d->clen[1]  = 0;
    return d;
}

static void kdic_close(DosFastDic *d) {
    if (!d) return;
    _dos_close(d->fd);
    _dos_mfree(d);
}

static int kdic_find_word(DosFastDic *d, const uint8_t *s, int slen, uint8_t *rd_out) {
    uint8_t b0 = s[0];
    int32_t lo = (int32_t)d->first_idx[b0];
    int32_t hi = (int32_t)d->first_idx[b0 + 1] - 1;
    uint8_t obuf[4], rec[48];
    while (lo <= hi) {
        int32_t mid = (lo + hi) >> 1;
        if (!kdic_read_cached(d, 0, d->off_word_offs + (uint32_t)mid * 4, obuf, 4)) return 0;
        uint32_t pool_abs = d->off_word_pool + kdic_be32(obuf);
        uint32_t avail = d->file_sz - pool_abs;
        uint32_t rlen = avail < 46 ? avail : 46;
        if (!kdic_read_cached(d, 1, pool_abs, rec, rlen)) return 0;
        int klen = rec[0];
        int m = klen < slen ? klen : slen;
        int c = memcmp(rec + 1, s, (size_t)m);
        if (c == 0) c = klen - slen;
        if (c == 0) {
            int rdlen = rec[1 + klen];
            if (1 + klen + 1 + rdlen <= (int)rlen) {
                memcpy(rd_out, rec + 1 + klen, (size_t)(1 + rdlen));
                return 1;
            }
            return 0;
        }
        if (c < 0) lo = mid + 1;
        else       hi = mid - 1;
    }
    return 0;
}

static int kdic_find_kanji(DosFastDic *d, uint16_t sjis, uint8_t *rd_out) {
    int32_t lo = 0, hi = (int32_t)d->n_kanji - 1;
    uint8_t ent[4], krec[32];
    while (lo <= hi) {
        int32_t mid = (lo + hi) >> 1;
        if (!kdic_read_cached(d, 0, d->off_kanji_ent + (uint32_t)mid * 4, ent, 4)) return 0;
        uint16_t key = kdic_be16(ent);
        if (key == sjis) {
            uint32_t pool_abs = d->off_kanji_pool + kdic_be16(ent + 2);
            uint32_t avail = d->file_sz - pool_abs;
            uint32_t rlen = avail < 32 ? avail : 32;
            if (!kdic_read_cached(d, 1, pool_abs, krec, rlen)) return 0;
            int rdlen = krec[0];
            if (1 + rdlen <= (int)rlen) {
                memcpy(rd_out, krec, (size_t)(1 + rdlen));
                return 1;
            }
            return 0;
        }
        if (key < sjis) lo = mid + 1;
        else            hi = mid - 1;
    }
    return 0;
}

static int kdic_emit_kana_sjis(const uint8_t *rd, uint8_t *out, int pos, int max_out) {
    int n = rd[0], i;
    for (i = 0; i < n && pos < max_out - 3; i++) {
        uint8_t id = rd[1 + i];
        if (id == 91) {
            out[pos++] = 0x81; out[pos++] = 0x5B;
        } else if (id >= 1 && id <= 86) {
            uint8_t idx = (uint8_t)(id - 1);
            out[pos++] = 0x83;
            out[pos++] = (uint8_t)(idx >= 0x3F ? (0x41 + idx) : (0x40 + idx));
        }
    }
    return pos;
}

static int kdic_is_sjis_kanji(uint8_t c0, uint8_t c1) {
    if (c1 < 0x40 || c1 == 0x7F || c1 > 0xFC) return 0;
    return (c0 >= 0x88 && c0 <= 0x9F) || (c0 >= 0xE0 && c0 <= 0xFC);
}

static int kdic_preprocess_sjis(DosFastDic *d, const char *in, char *out, int max_out) {
    const uint8_t *s = (const uint8_t *)in;
    int len = k_strlen(in);
    int i = 0, pos = 0, replaced = 0, prev_was_digit = 0;
    uint8_t rd[36];

    while (i < len && pos < max_out - 4) {
        uint8_t c0 = s[i];
        if (c0 < 0x80) {
            out[pos++] = (char)c0;
            prev_was_digit = (c0 >= '0' && c0 <= '9');
            i++;
            continue;
        }
        if ((c0 & 0xF0) == 0xE0 && i + 2 < len && (s[i + 1] & 0xC0) == 0x80 && (s[i + 2] & 0xC0) == 0x80) {
            out[pos++] = (char)s[i++];
            out[pos++] = (char)s[i++];
            out[pos++] = (char)s[i++];
            prev_was_digit = 0;
            continue;
        }
        if (i + 1 >= len) break;
        uint8_t c1 = s[i + 1];

        if (kdic_is_sjis_kanji(c0, c1) && prev_was_digit) {
            static const struct { uint16_t sjis; uint8_t rd[4]; } COUNTERS[] = {
                { 0x944E, {2, 45, 83} },     /* 年 */
                { 0x8C8E, {2, 12, 36} },     /* 月 */
                { 0x93FA, {2, 43, 33} },     /* 日 */
                { 0x8E9E, {1, 24} },         /* 時 */
                { 0x95AA, {2, 53, 83} },     /* 分 */
                { 0x9562, {3, 51, 71, 6} },  /* 秒 */
                { 0x897E, {2, 8, 83} },      /* 円 */
                { 0x906C, {2, 43, 83} },     /* 人 */
                { 0x89F1, {2, 11, 4} },      /* 回 */
                { 0x8CC2, {1, 19} },         /* 個 */
                { 0x9687, {2, 62, 4} },      /* 枚 */
                { 0x967B, {2, 59, 83} },     /* 本 */
                { 0x8DCE, {2, 21, 4} },      /* 歳 */
                { 0x94D4, {2, 48, 83} },     /* 番 */
            };
            uint16_t code = (uint16_t)(((uint16_t)c0 << 8) | c1);
            int ci;
            for (ci = 0; ci < (int)(sizeof(COUNTERS) / sizeof(COUNTERS[0])); ci++) {
                if (COUNTERS[ci].sjis == code) {
                    pos = kdic_emit_kana_sjis(COUNTERS[ci].rd, (uint8_t *)out, pos, max_out);
                    i += 2; replaced++; prev_was_digit = 0;
                    break;
                }
            }
            if (ci < (int)(sizeof(COUNTERS) / sizeof(COUNTERS[0]))) continue;
        }

        if (kdic_is_sjis_kanji(c0, c1) && !prev_was_digit) {
            int lens[6], nl = 0, p = i;
            while (p < len && (p - i) < 12 && nl < 6) {
                uint8_t b = s[p];
                p += (b < 0x80 || (b >= 0xA1 && b <= 0xDF)) ? 1 : 2;
                if (p <= len && (p - i) >= 4) lens[nl++] = p - i;
            }
            int match_l = 0, li;
            for (li = nl - 1; li >= 0; li--) {
                if (kdic_find_word(d, s + i, lens[li], rd)) {
                    match_l = lens[li];
                    break;
                }
            }
            if (match_l > 0) {
                pos = kdic_emit_kana_sjis(rd, (uint8_t *)out, pos, max_out);
                i += match_l; replaced++; prev_was_digit = 0;
                continue;
            }
            uint16_t code = (uint16_t)(((uint16_t)c0 << 8) | c1);
            if (kdic_find_kanji(d, code, rd)) {
                pos = kdic_emit_kana_sjis(rd, (uint8_t *)out, pos, max_out);
                i += 2; replaced++; prev_was_digit = 0;
                continue;
            }
        }
        prev_was_digit = (c0 == 0x82 && c1 >= 0x4F && c1 <= 0x58);
        out[pos++] = (char)c0;
        out[pos++] = (char)c1;
        i += 2;
    }
    out[pos] = '\0';
    return replaced;
}

static int dev_send_line(const char *dev_name, const char *line) {
    int fd = _dos_open(dev_name, 1);
    if (fd < 0) return 0;
    int len = k_strlen(line);
    if (len > 0) _dos_write(fd, line, len);
    _dos_write(fd, "\r\n", 2);
    _dos_close(fd);
    return 1;
}
#endif

/* ==========================================================================
 * 6. Human68k NUL Device Chain Scan / Install / Uninstall / CLI
 * ========================================================================== */
#ifdef __m68k__
extern char _end[];

static HumanDevHdr *find_nul_device(void) {
    uint32_t addr;
    for (addr = 0x006800UL; addr < 0x018000UL; addr += 2) {
        HumanDevHdr *h = (HumanDevHdr *)addr;
        if ((h->attr & 0x8004) == 0x8004 &&
            memcmp(h->name, "NUL     ", 8) == 0 &&
            h->next_dev > 0x006800UL && h->next_dev < 0xC00000UL) {
            return h;
        }
    }
    return NULL;
}

static KoyoriDevBlock *find_resident(HumanDevHdr *nul, HumanDevHdr **prev_out) {
    HumanDevHdr *prev = nul;
    uint32_t cur_addr = nul->next_dev;
    int guard = 0;
    while (cur_addr != 0xFFFFFFFFUL && cur_addr > 0x006800UL && cur_addr < 0xC00000UL && guard++ < 128) {
        KoyoriDevBlock *blk = (KoyoriDevBlock *)cur_addr;
        if (blk->magic == KOYORID_MAGIC) {
            if (prev_out) *prev_out = prev;
            return blk;
        }
        prev = &blk->hdr;
        cur_addr = blk->hdr.next_dev;
    }
    return NULL;
}
#endif

static void dos_put_koyori_utf8_as_sjis(const char *s) {
    char out[384];
    int pos = 0;
    const uint8_t *p = (const uint8_t *)s;
    while (*p && pos < (int)sizeof(out) - 3) {
        if (*p < 0x80) {
            out[pos++] = (char)*p++;
        } else if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            uint16_t u = (uint16_t)(((uint16_t)(p[0] & 15) << 12) |
                                    ((uint16_t)(p[1] & 63) << 6) |
                                    (p[2] & 63));
            if (u >= 0x3041 && u <= 0x3093) {
                out[pos++] = (char)0x82;
                out[pos++] = (char)(0x9F + (u - 0x3041));
            } else {
                out[pos++] = '?';
            }
            p += 3;
        } else {
            out[pos++] = (char)*p++;
        }
    }
    out[pos] = '\0';
    dos_puts(out);
}

static void print_help(void) {
    dos_puts("Koyori-TTS Zero Resident FM Driver for X68000 (koyorid.x v0.4)\r\n");
    dos_puts("Install / Manage TSR:\r\n");
    dos_puts("  koyorid.x [-dev <name>] [-trap <0-7>|-notrap] [-male] [-formant <pct>]\r\n");
    dos_puts("  koyorid.x -s                                      Show resident status\r\n");
    dos_puts("  koyorid.x -r                                      Uninstall resident driver\r\n");
    dos_puts("Speak via resident driver (client mode, zero extra resident RAM):\r\n");
    dos_puts("  koyorid.x [-dicfile <path>] [-nodic] [-v] <text>  Speak with optional DIC.DAT\r\n");
    dos_puts("  koyorid.x -male | -female | -formant <pct> | -stop\r\n");
    dos_puts("Convert / Print text for SPEAK without speaking (works even if not resident):\r\n");
    dos_puts("  koyorid.x -p [-dicfile <path>] [-nodic] <text>    Print DIC-converted SJIS\r\n");
    dos_puts("  koyorid.x -g2p [-dicfile <path>] [-nodic] <text>  Print final kana+accent (^)\r\n");
    dos_puts("Direct device redirection:\r\n");
    dos_puts("  echo konnichiha, koyori desu > TTS\r\n");
    dos_puts("  echo @male > TTS   /   echo @female > TTS   /   echo @stop > TTS\r\n");
}

static int parse_cmdline(const uint8_t *cmdline, char *buf, int buf_sz, char **argv, int max_argv) {
    int argc = 0;
    if (!cmdline) return 0;
    int len = (int)cmdline[0];
    if (len >= buf_sz) len = buf_sz - 1;
    memcpy(buf, cmdline + 1, (size_t)len);
    buf[len] = '\0';
    char *p = buf;
    while (*p && argc < max_argv) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (*p == '"') {
            p++;
            argv[argc++] = p;
            while (*p && *p != '"') p++;
            if (*p) *p++ = '\0';
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = '\0';
        }
    }
    return argc;
}

int koyorid_entry(uint32_t mcb_addr, const uint8_t *cmdline) {
    char argbuf[256];
    char *argv[24];
    int argc = parse_cmdline(cmdline, argbuf, (int)sizeof(argbuf), argv, 24);
    int opt_remove = 0, opt_status = 0, opt_stop = 0;
    int opt_male = 0, opt_female = 0, opt_fmt = -1;
    int opt_nodic = 0, opt_verbose = 0, opt_dic_explicit = 0;
    int opt_print = 0, opt_g2p = 0;
    int opt_trap_no = 6; /* default TRAP #6; -1 = disabled */
    const char *dev_name = "TTS";
    const char *dic_path = "DIC.DAT";
    char text_buf[256];
    int text_len = 0;
    int i;

    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "-help") == 0 || strcmp(argv[i], "-?") == 0) {
            print_help();
            return 0;
        } else if (strcmp(argv[i], "-r") == 0 || strcmp(argv[i], "-u") == 0) {
            opt_remove = 1;
        } else if (strcmp(argv[i], "-s") == 0) {
            opt_status = 1;
        } else if (strcmp(argv[i], "-stop") == 0) {
            opt_stop = 1;
        } else if (strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "-print") == 0 || strcmp(argv[i], "-dryrun") == 0) {
            opt_print = 1;
        } else if (strcmp(argv[i], "-g2p") == 0) {
            opt_print = 1;
            opt_g2p = 1;
        } else if (strcmp(argv[i], "-male") == 0) {
            opt_male = 1; opt_female = 0;
        } else if (strcmp(argv[i], "-female") == 0) {
            opt_female = 1; opt_male = 0;
        } else if ((strcmp(argv[i], "-formant") == 0 || strcmp(argv[i], "-fmt") == 0) && i + 1 < argc) {
            int v = k_atoi(argv[++i]);
            if (v >= 50 && v <= 150) opt_fmt = v;
        } else if ((strcmp(argv[i], "-speed") == 0 || strcmp(argv[i], "-spd") == 0) && i + 1 < argc) {
            int v = k_atoi(argv[++i]);
            if (v >= 50 && v <= 400) z_speed_pct = v;
        } else if (strcmp(argv[i], "-dev") == 0 && i + 1 < argc) {
            dev_name = argv[++i];
        } else if (strcmp(argv[i], "-trap") == 0 && i + 1 < argc) {
            int t = k_atoi(argv[++i]);
            if (t >= 0 && t <= 7) opt_trap_no = t;
        } else if (strcmp(argv[i], "-notrap") == 0) {
            opt_trap_no = -1;
        } else if ((strcmp(argv[i], "-dicfile") == 0 || strcmp(argv[i], "-df") == 0) && i + 1 < argc) {
            dic_path = argv[++i];
            opt_dic_explicit = 1;
        } else if (strcmp(argv[i], "-nodic") == 0) {
            opt_nodic = 1;
        } else if (strcmp(argv[i], "-v") == 0) {
            opt_verbose = 1;
        } else {
            int alen = k_strlen(argv[i]);
            if (text_len > 0 && text_len < (int)sizeof(text_buf) - 2) text_buf[text_len++] = ' ';
            if (text_len + alen >= (int)sizeof(text_buf)) alen = (int)sizeof(text_buf) - 1 - text_len;
            if (alen > 0) {
                memcpy(text_buf + text_len, argv[i], (size_t)alen);
                text_len += alen;
            }
        }
    }
    text_buf[text_len] = '\0';

#ifdef __m68k__
    /* Print-only conversion mode (-p / -g2p): works even without resident driver */
    if (opt_print) {
        if (text_len == 0) {
            dos_puts("Usage: koyorid.x -p|-g2p [-dicfile <path>] [-nodic] <text>\r\n");
            return 1;
        }
        char dic_out[384];
        const char *res_text = text_buf;
        if (!opt_nodic) {
            DosFastDic *dic = kdic_open(dic_path);
            if (dic) {
                int rep = kdic_preprocess_sjis(dic, text_buf, dic_out, (int)sizeof(dic_out));
                kdic_close(dic);
                if (rep > 0) res_text = dic_out;
            } else if (opt_dic_explicit) {
                dos_puts("Warning: could not open dictionary: ");
                dos_puts(dic_path); dos_puts("\r\n");
            }
        }
        if (opt_g2p) {
            char g2p_utf8[384];
            g2p_to_koyori_utf8(res_text, g2p_utf8, (int)sizeof(g2p_utf8), 1);
            dos_put_koyori_utf8_as_sjis(g2p_utf8);
        } else {
            dos_puts(res_text);
        }
        dos_puts("\r\n");
        return 0;
    }

    int ssp = _iocs_b_super(0);
    HumanDevHdr *nul = find_nul_device();
    if (!nul) {
        _iocs_b_super(ssp);
        dos_puts("Error: could not locate Human68k NUL device chain.\r\n");
        return 1;
    }
    HumanDevHdr *prev = NULL;
    KoyoriDevBlock *res = find_resident(nul, &prev);

    if (opt_status) {
        if (!res) {
            _iocs_b_super(ssp);
            dos_puts("koyorid.x is NOT resident.\r\n");
            return 0;
        }
        char dname[9];
        memcpy(dname, res->hdr.name, 8);
        dname[8] = '\0';
        uint16_t qlen = (uint16_t)((*res->p_head - *res->p_tail) & FMQ_MASK);
        uint32_t utts = *res->p_utts;
        uint32_t ticks = *res->p_ticks;
        uint32_t rbytes = res->res_bytes;
        int fmt = *res->p_fmt_pct;
        int pit = *res->p_pitch_pct;
        int tno = (int)res->trap_no;
        _iocs_b_super(ssp);
        dos_puts("koyorid.x resident: device=["); dos_puts(dname);
        dos_puts("] ("); dos_put_u32(rbytes); dos_puts(" bytes");
        if (tno >= 0) { dos_puts(", TRAP #"); dos_put_u32((uint32_t)tno); }
        dos_puts(")\r\n  Voice: formant=");
        dos_put_u32((uint32_t)fmt); dos_puts("%, pitch="); dos_put_u32((uint32_t)pit);
        dos_puts("% | Queued="); dos_put_u32((uint32_t)qlen);
        dos_puts(" frames | Spoken="); dos_put_u32(utts);
        dos_puts(" | TimerB="); dos_put_u32(ticks); dos_puts("\r\n");
        return 0;
    }

    if (opt_remove) {
        if (!res) {
            _iocs_b_super(ssp);
            dos_puts("koyorid.x is not resident.\r\n");
            return 1;
        }
        res->p_stop_fn();
        if (res->trap_no >= 0 && res->trap_no <= 7) {
            volatile uint32_t *vec = (volatile uint32_t *)(0x80UL + (uint32_t)res->trap_no * 4UL);
            if (*vec == (uint32_t)res->trap_entry) {
                *vec = res->old_trap_vec;
            }
        }
        prev->next_dev = res->hdr.next_dev;
        void *psp = (void *)res->psp_addr;
        _iocs_b_super(ssp);
        _dos_mfree(psp);
        dos_puts("koyorid.x uninstalled and memory freed.\r\n");
        return 0;
    }

    int want_client = (text_len > 0 || opt_stop || (res && (opt_male || opt_female || opt_fmt >= 0)));
    if (want_client) {
        if (!res) {
            _iocs_b_super(ssp);
            dos_puts("koyorid.x is not resident. Run 'koyorid.x' first to install.\r\n");
            return 1;
        }
        /* Copy resident device name & trim trailing spaces for _dos_open() */
        char dname[9];
        memcpy(dname, res->hdr.name, 8);
        dname[8] = '\0';
        int dn = 8;
        while (dn > 0 && dname[dn - 1] == ' ') dname[--dn] = '\0';
        _iocs_b_super(ssp);

        if (opt_stop)   dev_send_line(dname, "@stop");
        if (opt_male)   dev_send_line(dname, "@male");
        if (opt_female) dev_send_line(dname, "@female");
        if (opt_fmt >= 50 && opt_fmt <= 150) {
            char fcmd[16];
            fcmd[0] = '@'; fcmd[1] = 'f'; fcmd[2] = 'm'; fcmd[3] = 't'; fcmd[4] = ' ';
            int p = 5, v = opt_fmt;
            if (v >= 100) { fcmd[p++] = (char)('0' + v / 100); v %= 100; fcmd[p++] = (char)('0' + v / 10); fcmd[p++] = (char)('0' + v % 10); }
            else { fcmd[p++] = (char)('0' + v / 10); fcmd[p++] = (char)('0' + v % 10); }
            fcmd[p] = '\0';
            dev_send_line(dname, fcmd);
        }
        if (text_len > 0) {
            char dic_out[384];
            const char *to_send = text_buf;
            if (!opt_nodic) {
                DosFastDic *dic = kdic_open(dic_path);
                if (dic) {
                    int rep = kdic_preprocess_sjis(dic, text_buf, dic_out, (int)sizeof(dic_out));
                    kdic_close(dic);
                    if (rep > 0) to_send = dic_out;
                    if (opt_verbose) {
                        dos_puts("DIC ("); dos_puts(dic_path); dos_puts(", ");
                        dos_put_u32((uint32_t)rep); dos_puts(" hits): ");
                        dos_puts(to_send); dos_puts("\r\n");
                    }
                } else if (opt_dic_explicit) {
                    dos_puts("Warning: could not open dictionary: ");
                    dos_puts(dic_path); dos_puts("\r\n");
                }
            } else if (opt_verbose) {
                dos_puts("Send: "); dos_puts(to_send); dos_puts("\r\n");
            }
            if (!dev_send_line(dname, to_send)) {
                dos_puts("Error: could not write to device ["); dos_puts(dname); dos_puts("].\r\n");
                return 1;
            }
        }
        return 0;
    }

    if (res) {
        _iocs_b_super(ssp);
        dos_puts("koyorid.x is already resident (use -r to uninstall, -s for status, or pass text to speak).\r\n");
        return 1;
    }

    if (opt_male) { g_formant_pct = 80; g_pitch_pct = 55; }
    if (opt_fmt >= 50 && opt_fmt <= 150) g_formant_pct = opt_fmt;

    /* Populate Human68k character device header */
    memset(&g_dev_blk, 0, sizeof(g_dev_blk));
    g_dev_blk.hdr.attr      = 0x8000; /* Character device */
    g_dev_blk.hdr.strategy  = (uint32_t)koyorid_dev_strategy;
    g_dev_blk.hdr.interrupt = (uint32_t)koyorid_dev_interrupt;
    memset(g_dev_blk.hdr.name, ' ', 8);
    for (i = 0; i < 8 && dev_name[i]; i++) {
        char c = dev_name[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        g_dev_blk.hdr.name[i] = c;
    }

    uint32_t psp_base = mcb_addr + 0x10UL;
    uint32_t prg_len  = (uint32_t)_end - (mcb_addr + 0x100UL);

    g_dev_blk.magic       = KOYORID_MAGIC;
    g_dev_blk.psp_addr    = psp_base;
    g_dev_blk.res_bytes   = prg_len;
    g_dev_blk.p_head      = &g_fmq_head;
    g_dev_blk.p_tail      = &g_fmq_tail;
    g_dev_blk.p_utts      = &g_total_utts;
    g_dev_blk.p_ticks     = &g_total_ticks;
    g_dev_blk.p_fmt_pct   = &g_formant_pct;
    g_dev_blk.p_pitch_pct = &g_pitch_pct;
    g_dev_blk.p_stop_fn   = koyorid_shutdown_hw;
    g_dev_blk.trap_no     = (int8_t)opt_trap_no;
    g_dev_blk.trap_entry  = (void *)koyorid_trap_entry;
    if (opt_trap_no >= 0 && opt_trap_no <= 7) {
        g_dev_blk.old_trap_vec = (uint32_t)_iocs_b_intvcs(0x20 + opt_trap_no, (void *)koyorid_trap_entry);
    }

    /* Link into Human68k device chain right after NUL */
    g_dev_blk.hdr.next_dev = nul->next_dev;
    nul->next_dev          = (uint32_t)&g_dev_blk.hdr;

    /* Arm YM2151 Timer-B (CLKB=0xD9 -> 9.984ms = 100.16 Hz) via _iocs_opmintst */
    opm_hw_write_raw(0x14, 0x30);
    _iocs_opmintst(koyorid_timerb_isr);
    opm_hw_write_raw(0x12, 0xD9);
    opm_hw_write_raw(0x14, 0x2A);

    _iocs_b_super(ssp);

    char dname[9];
    memcpy(dname, g_dev_blk.hdr.name, 8);
    dname[8] = '\0';
    dos_puts("koyorid.x installed: device=["); dos_puts(dname);
    dos_puts("] ("); dos_put_u32(prg_len);
    dos_puts(" bytes, YM2151 Timer-B 10ms FM");
    if (opt_trap_no >= 0) { dos_puts(", TRAP #"); dos_put_u32((uint32_t)opt_trap_no); }
    dos_puts(")\r\n");
    _dos_keeppr((int)prg_len, 0);
    return 0;
#else
    (void)mcb_addr; (void)opt_remove; (void)opt_status; (void)dev_name;
    return 0;
#endif
}

#ifdef __m68k__
/* Minimal zero-CRT Human68k entry point (zero x68kcrt0, zero newlib!) */
__asm__(
    ".text\n\t"
    ".even\n\t"
    ".globl _start\n"
    "_start:\n\t"
    "lea __bss_start, %a5\n\t"
    "lea _end, %a6\n"
    "1:\n\t"
    "cmp.l %a6, %a5\n\t"
    "bcc.s 2f\n\t"
    "clr.l (%a5)+\n\t"
    "bra.s 1b\n"
    "2:\n\t"
    "lea 4096(%a6), %sp\n\t"
    "lea 16(%a0), %a5\n\t"
    "move.l %sp, %d0\n\t"
    "sub.l %a5, %d0\n\t"
    "move.l %d0, -(%sp)\n\t"
    "move.l %a5, -(%sp)\n\t"
    ".short 0xff4a\n\t"
    "addq.l #8, %sp\n\t"
    "move.l %a2, -(%sp)\n\t"
    "move.l %a0, -(%sp)\n\t"
    "jsr koyorid_entry\n\t"
    "addq.l #8, %sp\n\t"
    "move.w %d0, -(%sp)\n\t"
    ".short 0xff4c\n\t"
);
#endif
