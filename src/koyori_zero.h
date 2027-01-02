/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * koyori_zero.h - Koyori-TTS Zero (0-NN decision-tree + 16 kHz overlap-add) for X68000
 * Adapted from https://github.com/yossy79/Koyori-TTS-Zero (Apache-2.0 code;
 * speaker data in zero_voice.h / zero_phrase.h under Koyori Model License 2.0).
 *
 * Outputs 12-bit signed PCM directly into koyori_x68k's OKI MSM6258V ADPCM encoder
 * with Linked-Array-Chain DMA streaming (-stream) at 15.625 kHz (-15k) or 7.8125 kHz (-7k).
 */
#ifndef KOYORI_ZERO_H
#define KOYORI_ZERO_H

#include <stdint.h>
#include <limits.h>

#ifndef FLASH
#define FLASH
#endif
#include "zero_voice.h"
#include "zero_phrase.h"
#include "zero_opm.h"

enum { Z_PAUSE = 3, Z_EOS = 255, Z_MASK = 63, Z_ACCENT = 64, Z_NUCLEUS = 128 };
#ifndef Z_GAP
#define Z_GAP 16
#endif
#define Z_VR8 24
#define Z_UR8 10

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

static uint8_t  z_toks[1024];
static uint16_t z_tok_pos, z_tok_len;
static const uint8_t *z_in_ptr;
static uint8_t  z_ch, z_next_vowel, z_last_vowel, z_level;

static uint8_t  z_context[2 * WINDOW + 1];
static uint16_t z_cursor;
static uint16_t z_seed, z_phase;
static int16_t  z_pitch_q4, z_ring[512];
static const uint8_t *z_previous;

/* Output / streaming state */
static uint32_t z_samples;
static int      z_skip_lead;
static int      z_upsample_2x;
static int      z_decim_phase;
static int16_t  z_decim_prev;
static int      z_stream_mode;
static int      z_adpcm_mode;
static int      z_adpcm_chunk_bytes;

static inline uint16_t z_word_at(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static inline int16_t z_sat_add(int16_t a, int16_t b) {
#ifdef __m68k__
    int16_t r = a;
    __asm__ volatile (
        "add.w %1, %0\n\t"
        "bvc.s 1f\n\t"
        "bmi.s 2f\n\t"
        "move.w #-32768, %0\n\t"
        "bra.s 1f\n\t"
        "2: move.w #32767, %0\n\t"
        "1:"
        : "+d"(r) : "d"(b) : "cc"
    );
    return r;
#else
    int32_t s = (int32_t)a + (int32_t)b;
    if (s > 32767) return 32767;
    if (s < -32768) return -32768;
    return (int16_t)s;
#endif
}

/* Read next character from UTF-8 or Shift-JIS (CP932) or ASCII Romaji */
static uint8_t z_read_char(void) {
    uint8_t a = *z_in_ptr;
    if (a == 0) return 0;
    z_in_ptr++;
    if (a < 128) return (a >= 'A' && a <= 'Z') ? (uint8_t)(a + 32) : a;

    /* UTF-8 3-byte Japanese (0xE2/0xE3/0xEF) */
    if ((a & 0xF0) == 0xE0 && (z_in_ptr[0] & 0xC0) == 0x80 && (z_in_ptr[1] & 0xC0) == 0x80) {
        uint8_t b = *z_in_ptr++;
        uint8_t c = *z_in_ptr++;
        uint16_t u = (uint16_t)(((uint16_t)(a & 15) << 12) | ((uint16_t)(b & 63) << 6) | (c & 63));
        if (u >= 0x30A1 && u <= 0x30F6) u = (uint16_t)(u - 0x60);
        if (u == 0x3094) u = 0x3076; /* ゔ -> ぶ */
        else if (u == 0x3095) u = 0x304B; /* ゕ -> か */
        else if (u == 0x3096) u = 0x3051; /* ゖ -> け */
        if (u >= 0x3041 && u <= 0x3093) return (uint8_t)(128 + (u - 0x3041));
        if (u == 0x3001 || u == 0x3002 || u == 0xFF0C || u == 0xFF0E || u == 0xFF01 || u == 0xFF1F) return ',';
        if (u == 0x3000 || u == 0x30FB || u == 0xFF0F) return ' ';
        if (u == 0x30FC) return '-';
        if (u == 0x2193) return '^';
        return 127;
    }

    /* Shift-JIS (CP932) 2-byte */
    uint8_t c1 = *z_in_ptr;
    if (c1 == 0) return 127;
    z_in_ptr++;
    if (a == 0x82 && c1 >= 0x9F && c1 <= 0xF1) {
        return (uint8_t)(128 + (c1 - 0x9F));
    }
    if (a == 0x83 && c1 >= 0x40 && c1 <= 0x96 && c1 != 0x7F) {
        uint8_t idx = (uint8_t)((c1 >= 0x80) ? (c1 - 0x41) : (c1 - 0x40));
        if (idx == 83) idx = 53;      /* ヴ -> ぶ */
        else if (idx == 84) idx = 10; /* ヵ -> か */
        else if (idx == 85) idx = 16; /* ヶ -> け */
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
    if (z_next_vowel) {
        uint8_t t = z_next_vowel;
        z_next_vowel = 0;
        return t;
    }
    if (!z_level) {
        z_ch = z_read_char();
        z_level = 1;
        return Z_PAUSE;
    }
    while (z_ch == '|' || z_ch == ' ' || z_ch == '\'') {
        if (z_ch != '\'') z_level = 1;
        z_ch = z_read_char();
    }
    if (!z_ch) {
        if (z_level == 1) return Z_EOS;
        z_level = 1;
        return Z_PAUSE;
    }
    uint8_t a = z_ch, b = 0, v = 0;
    z_ch = z_read_char();
    if (a == ',' || a == '.' || a == '!' || a == '?') {
        z_level = 1;
        return Z_PAUSE;
    }
    if (a == '-') {
        v = z_last_vowel;
    } else if (a >= 128) {
        uint8_t entry = z_kana_rows[a - 128];
        if (entry == 7) {
            /* Fallback for standalone small kana (ぁぃぅぇぉゃゅょゎ) -> full-size */
            uint8_t idx = (uint8_t)(a - 128);
            if (idx <= 8 && (idx & 1) == 0) entry = z_kana_rows[idx + 1];
            else if (idx == 66 || idx == 68 || idx == 70) entry = z_kana_rows[idx + 1];
            else if (idx == 77) entry = z_kana_rows[78];
        }
        b = z_row_c[entry >> 3];
        v = z_vowel[entry & 7];
        if (v == 15 && (z_ch == 194 || z_ch == 196 || z_ch == 198)) {
            uint8_t pal = z_palatal[b];
            if (pal) {
                b = pal;
                v = (z_ch == 194) ? 4 : (z_ch == 196) ? 33 : 23;
                z_ch = z_read_char();
            }
        } else if (z_ch == 128 || z_ch == 130 || z_ch == 132 || z_ch == 134 || z_ch == 136) {
            /* Foreign loanword combos: ファ/フィ/フェ/フォ, ティ/ディ, ウィ/ウェ/ウォ, チェ/シェ/ジェ */
            static const uint8_t sm_v[5] = {4, 15, 33, 9, 23};
            v = sm_v[(z_ch - 128) >> 1];
            z_ch = z_read_char();
        }
    } else {
        uint8_t c = z_roman(a);
        if (c & 128) v = c & 63;
        else if (a == 'n' && !(z_roman(z_ch) & 128) && z_ch != 'y') v = 1;
        else if (a == 'q' || (a == z_ch && c)) v = 26;
        else if (c) {
            b = c;
            if ((a == 'c' || a == 's') && z_ch == 'h') { b = (a == 's') ? 30 : 7; z_ch = z_read_char(); }
            else if (a == 't' && z_ch == 's') { b = 32; z_ch = z_read_char(); }
            else if (z_ch == 'y') { b = z_palatal[b]; z_ch = z_read_char(); }
            if (!(z_roman(z_ch) & 128)) return 0;
            v = z_roman(z_ch) & 63;
            z_ch = z_read_char();
            if (v == 15 && (b == 29 || b == 31 || b == 36)) b = (b == 29) ? 30 : (b == 31) ? 7 : 16;
            if (v == 33 && (b == 31 || b == 13)) b = (b == 31) ? 32 : 10;
        }
    }
    if (!v) return 0;
    z_last_vowel = v;
    uint8_t fl = (z_level == 2) ? Z_ACCENT : 0;
    if (z_ch == '^') {
        fl = Z_NUCLEUS | Z_ACCENT;
        z_level = 3;
        z_ch = z_read_char();
    } else if (z_level == 1) {
        z_level = 2;
    }
    if (!b) return (uint8_t)(v | fl);
    z_next_vowel = (uint8_t)(v | fl);
    return (uint8_t)(b | fl);
}

static int z_parse_text(const char *text) {
    z_in_ptr = (const uint8_t *)text;
    z_ch = 0; z_next_vowel = 0; z_last_vowel = 0; z_level = 0;
    z_tok_len = 0; z_tok_pos = 0;
    for (;;) {
        uint8_t t = z_read_text_token();
        if (t == 0) return 0;
        if (z_tok_len >= (uint16_t)(sizeof(z_toks) - 1)) return 0;
        z_toks[z_tok_len++] = t;
        if (t == Z_EOS) return 1;
    }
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

static inline void z_flush_dma_chunk(void) {
#ifdef __m68k__
    if (!z_stream_mode) return;
    uint32_t clen = g_adpcm.out_bytes - g_rs.chunk_off;
    if ((int)clen >= z_adpcm_chunk_bytes && g_rs.nchunks < DMA_MAX_CHUNKS - 1) {
        int nc = g_rs.nchunks;
        g_rs.chain[nc].addr = g_adpcm.buf + g_rs.chunk_off;
        g_rs.chain[nc].len  = (unsigned short)clen;
        g_rs.chain[nc].next = NULL;
        if (nc > 0) g_rs.chain[nc - 1].next = &g_rs.chain[nc];
        __asm__ __volatile__ ("" ::: "memory");
        if (!g_rs.started && nc + 1 >= g_rs.preroll_chunks) {
            struct iocs_time ts1 = _iocs_ontime();
            g_stream_start_cs = ts1.sec - g_rs.ts0.sec;
            if (g_stream_start_cs < 0) g_stream_start_cs += 8640000;
            _iocs_adpcmlot(&g_rs.chain[0], z_adpcm_mode);
            g_rs.started = 1;
        } else if (g_rs.started && _iocs_adpcmsns() == 0) {
            g_stream_underruns++;
            _iocs_adpcmlot(&g_rs.chain[nc], z_adpcm_mode);
        }
        g_rs.nchunks = nc + 1;
        g_rs.chunk_off = g_adpcm.out_bytes;
    }
#endif
}

static inline void z_adpcm_push(int16_t s12) {
    uint8_t code;
    ADPCM_ENCODE_NIBBLE12(s12, g_adpcm.est, g_adpcm.step_idx, ADPCM_STEP, ADPCM_DIFF, code);
    if (!g_adpcm.nibble_hi) {
        g_adpcm.cur_byte = code;
        g_adpcm.nibble_hi = 1;
    } else {
        if (g_adpcm.out_bytes < ADPCM_BUF_SIZE) {
            g_adpcm.buf[g_adpcm.out_bytes++] = (uint8_t)(g_adpcm.cur_byte | (code << 4));
        }
        g_adpcm.nibble_hi = 0;
    }
}

static inline int16_t z_scale_q7_to_s12(int16_t x) {
    int16_t s = (int16_t)(x >> 2);
    if (s > 1600)       s = (int16_t)(1600 + ((s - 1600) >> 2));
    else if (s < -1600) s = (int16_t)(-1600 - ((-s - 1600) >> 2));
    if (s > 2047) s = 2047;
    else if (s < -2047) s = -2047;
    return s;
}

/* Batch register-resident 68000 ASM ADPCM encoder for n_pairs (2*n_pairs Q7 samples -> n_pairs ADPCM bytes) */
static void z_adpcm_enc_pairs_68k(const int16_t *src, uint8_t *dst, int n_pairs,
                                  int16_t *est_io, int8_t *sidx_io) {
#ifdef __m68k__
    register int16_t est __asm__("d0") = *est_io;
    register int16_t sidx2 __asm__("d1") = (int16_t)((*sidx_io) << 1);
    const void *args[5] = { src, dst, ADPCM_STEP, ADPCM_DIFF2, (const void *)(long)(n_pairs - 1) };
    __asm__ __volatile__ (
        "movem.l %%d2-%%d7/%%a2-%%a4,-(%%sp)\n\t"
        "move.l  %2,%%a4\n\t"      /* args */
        "move.l  0(%%a4),%%a0\n\t" /* src */
        "move.l  4(%%a4),%%a1\n\t" /* dst */
        "move.l  8(%%a4),%%a2\n\t" /* ADPCM_STEP */
        "move.l  12(%%a4),%%a3\n\t"/* ADPCM_DIFF2 */
        "move.l  16(%%a4),%%d7\n\t"/* n_pairs - 1 */
        "10:\n\t"
        /* --- Sample 0 -> low nibble in d6 --- */
        "move.w  (%%a0)+,%%d2\n\t"
        "asr.w   #2,%%d2\n\t"
        "cmp.w   #1600,%%d2\n\t"
        "ble.s   11f\n\t"
        "sub.w   #1600,%%d2\n\t"
        "asr.w   #2,%%d2\n\t"
        "add.w   #1600,%%d2\n\t"
        "cmp.w   #2047,%%d2\n\t"
        "ble.s   12f\n\t"
        "move.w  #2047,%%d2\n\t"
        "bra.s   12f\n\t"
        "11:\n\t"
        "cmp.w   #-1600,%%d2\n\t"
        "bge.s   12f\n\t"
        "neg.w   %%d2\n\t"
        "sub.w   #1600,%%d2\n\t"
        "asr.w   #2,%%d2\n\t"
        "add.w   #1600,%%d2\n\t"
        "neg.w   %%d2\n\t"
        "cmp.w   #-2047,%%d2\n\t"
        "bge.s   12f\n\t"
        "move.w  #-2047,%%d2\n\t"
        "12:\n\t"
        "moveq   #0,%%d3\n\t"
        "sub.w   %0,%%d2\n\t"
        "bpl.s   13f\n\t"
        "moveq   #8,%%d3\n\t"
        "neg.w   %%d2\n\t"
        "13:\n\t"
        "move.w  0(%%a2,%1.w),%%d4\n\t"
        "move.w  %%d4,%%d5\n\t"
        "asr.w   #3,%%d5\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   14f\n\t"
        "or.w    #4,%%d3\n\t"
        "sub.w   %%d4,%%d2\n\t"
        "add.w   %%d4,%%d5\n\t"
        "14:\n\t"
        "asr.w   #1,%%d4\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   15f\n\t"
        "or.w    #2,%%d3\n\t"
        "sub.w   %%d4,%%d2\n\t"
        "add.w   %%d4,%%d5\n\t"
        "15:\n\t"
        "asr.w   #1,%%d4\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   16f\n\t"
        "or.w    #1,%%d3\n\t"
        "add.w   %%d4,%%d5\n\t"
        "16:\n\t"
        "btst    #3,%%d3\n\t"
        "beq.s   17f\n\t"
        "sub.w   %%d5,%0\n\t"
        "cmp.w   #-2048,%0\n\t"
        "bge.s   18f\n\t"
        "move.w  #-2048,%0\n\t"
        "bra.s   18f\n\t"
        "17:\n\t"
        "add.w   %%d5,%0\n\t"
        "cmp.w   #2047,%0\n\t"
        "ble.s   18f\n\t"
        "move.w  #2047,%0\n\t"
        "18:\n\t"
        "move.w  %%d3,%%d6\n\t"
        "and.w   #7,%%d3\n\t"
        "move.b  0(%%a3,%%d3.w),%%d2\n\t"
        "ext.w   %%d2\n\t"
        "add.w   %%d2,%1\n\t"
        "bpl.s   19f\n\t"
        "moveq   #0,%1\n\t"
        "bra.s   20f\n\t"
        "19:\n\t"
        "cmp.w   #96,%1\n\t"
        "ble.s   20f\n\t"
        "moveq   #96,%1\n\t"
        "20:\n\t"
        /* --- Sample 1 -> high nibble in d3 --- */
        "move.w  (%%a0)+,%%d2\n\t"
        "asr.w   #2,%%d2\n\t"
        "cmp.w   #1600,%%d2\n\t"
        "ble.s   21f\n\t"
        "sub.w   #1600,%%d2\n\t"
        "asr.w   #2,%%d2\n\t"
        "add.w   #1600,%%d2\n\t"
        "cmp.w   #2047,%%d2\n\t"
        "ble.s   22f\n\t"
        "move.w  #2047,%%d2\n\t"
        "bra.s   22f\n\t"
        "21:\n\t"
        "cmp.w   #-1600,%%d2\n\t"
        "bge.s   22f\n\t"
        "neg.w   %%d2\n\t"
        "sub.w   #1600,%%d2\n\t"
        "asr.w   #2,%%d2\n\t"
        "add.w   #1600,%%d2\n\t"
        "neg.w   %%d2\n\t"
        "cmp.w   #-2047,%%d2\n\t"
        "bge.s   22f\n\t"
        "move.w  #-2047,%%d2\n\t"
        "22:\n\t"
        "moveq   #0,%%d3\n\t"
        "sub.w   %0,%%d2\n\t"
        "bpl.s   23f\n\t"
        "moveq   #8,%%d3\n\t"
        "neg.w   %%d2\n\t"
        "23:\n\t"
        "move.w  0(%%a2,%1.w),%%d4\n\t"
        "move.w  %%d4,%%d5\n\t"
        "asr.w   #3,%%d5\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   24f\n\t"
        "or.w    #4,%%d3\n\t"
        "sub.w   %%d4,%%d2\n\t"
        "add.w   %%d4,%%d5\n\t"
        "24:\n\t"
        "asr.w   #1,%%d4\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   25f\n\t"
        "or.w    #2,%%d3\n\t"
        "sub.w   %%d4,%%d2\n\t"
        "add.w   %%d4,%%d5\n\t"
        "25:\n\t"
        "asr.w   #1,%%d4\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   26f\n\t"
        "or.w    #1,%%d3\n\t"
        "add.w   %%d4,%%d5\n\t"
        "26:\n\t"
        "btst    #3,%%d3\n\t"
        "beq.s   27f\n\t"
        "sub.w   %%d5,%0\n\t"
        "cmp.w   #-2048,%0\n\t"
        "bge.s   28f\n\t"
        "move.w  #-2048,%0\n\t"
        "bra.s   28f\n\t"
        "27:\n\t"
        "add.w   %%d5,%0\n\t"
        "cmp.w   #2047,%0\n\t"
        "ble.s   28f\n\t"
        "move.w  #2047,%0\n\t"
        "28:\n\t"
        "move.w  %%d3,%%d2\n\t"
        "lsl.w   #4,%%d2\n\t"
        "or.w    %%d6,%%d2\n\t"
        "move.b  %%d2,(%%a1)+\n\t"
        "and.w   #7,%%d3\n\t"
        "move.b  0(%%a3,%%d3.w),%%d2\n\t"
        "ext.w   %%d2\n\t"
        "add.w   %%d2,%1\n\t"
        "bpl.s   29f\n\t"
        "moveq   #0,%1\n\t"
        "bra.s   30f\n\t"
        "29:\n\t"
        "cmp.w   #96,%1\n\t"
        "ble.s   30f\n\t"
        "moveq   #96,%1\n\t"
        "30:\n\t"
        "dbra    %%d7,10b\n\t"
        "movem.l (%%sp)+,%%d2-%%d7/%%a2-%%a4\n\t"
        : "+d"(est), "+d"(sidx2)
        : "a"(args)
        : "a0", "a1", "cc", "memory"
    );
    *est_io = est;
    *sidx_io = (int8_t)(sidx2 >> 1);
#else
    int k;
    int16_t est = *est_io;
    int8_t sidx = *sidx_io;
    for (k = 0; k < n_pairs; k++) {
        uint8_t c0, c1;
        ADPCM_ENCODE_NIBBLE12(z_scale_q7_to_s12(src[2 * k]),     est, sidx, ADPCM_STEP, ADPCM_DIFF, c0);
        ADPCM_ENCODE_NIBBLE12(z_scale_q7_to_s12(src[2 * k + 1]), est, sidx, ADPCM_STEP, ADPCM_DIFF, c1);
        dst[k] = (uint8_t)(c0 | (c1 << 4));
    }
    *est_io = est;
    *sidx_io = sidx;
#endif
}

static inline uint8_t z_scaled(uint8_t gain, uint8_t weight) {
#ifdef __m68k__
    uint16_t g = gain, w = weight;
    __asm__ ("mulu.w %1,%0" : "+d"(g) : "d"(w) : "cc");
    return (uint8_t)((g + 64U) >> 7);
#else
    return (uint8_t)(((uint16_t)gain * weight + 64) >> 7);
#endif
}

/* Build scaled impulse buf[0..n-1] = u*ga + v*gb in tight 68000 ASM */
static __attribute__((noinline)) void z_build_buf(const int8_t *u, const int8_t *v, uint8_t ga, uint8_t gb,
                                                  int n, int is_noise, int16_t *buf) {
#ifdef __m68k__
    int16_t cnt = (int16_t)(n - 1);
    if (u == v || gb == 0 || ga == 0) {
        const int8_t *src = (ga == 0 && u != v) ? v : u;
        int16_t g = (u == v) ? (int16_t)((int16_t)ga + (int16_t)gb) : (int16_t)((gb == 0) ? ga : gb);
        if (is_noise) {
            __asm__ __volatile__ (
                "1:\n\t"
                "move.b  (%0)+,%%d0\n\t"
                "ext.w   %%d0\n\t"
                "muls.w  %3,%%d0\n\t"
                "addq.w  #4,%%d0\n\t"
                "asr.w   #3,%%d0\n\t"
                "move.w  %%d0,(%1)+\n\t"
                "dbra    %2,1b\n\t"
                : "+a"(src), "+a"(buf), "+d"(cnt)
                : "d"(g)
                : "d0", "cc", "memory"
            );
        } else {
            __asm__ __volatile__ (
                "1:\n\t"
                "move.b  (%0)+,%%d0\n\t"
                "ext.w   %%d0\n\t"
                "muls.w  %3,%%d0\n\t"
                "move.w  %%d0,(%1)+\n\t"
                "dbra    %2,1b\n\t"
                : "+a"(src), "+a"(buf), "+d"(cnt)
                : "d"(g)
                : "d0", "cc", "memory"
            );
        }
    } else {
        int16_t g0 = (int16_t)ga, g1 = (int16_t)gb;
        if (is_noise) {
            __asm__ __volatile__ (
                "1:\n\t"
                "move.b  (%0)+,%%d0\n\t"
                "ext.w   %%d0\n\t"
                "muls.w  %4,%%d0\n\t"
                "move.b  (%1)+,%%d1\n\t"
                "ext.w   %%d1\n\t"
                "muls.w  %5,%%d1\n\t"
                "add.w   %%d1,%%d0\n\t"
                "addq.w  #4,%%d0\n\t"
                "asr.w   #3,%%d0\n\t"
                "move.w  %%d0,(%2)+\n\t"
                "dbra    %3,1b\n\t"
                : "+a"(u), "+a"(v), "+a"(buf), "+d"(cnt)
                : "d"(g0), "d"(g1)
                : "d0", "d1", "cc", "memory"
            );
        } else {
            __asm__ __volatile__ (
                "1:\n\t"
                "move.b  (%0)+,%%d0\n\t"
                "ext.w   %%d0\n\t"
                "muls.w  %4,%%d0\n\t"
                "move.b  (%1)+,%%d1\n\t"
                "ext.w   %%d1\n\t"
                "muls.w  %5,%%d1\n\t"
                "add.w   %%d1,%%d0\n\t"
                "move.w  %%d0,(%2)+\n\t"
                "dbra    %3,1b\n\t"
                : "+a"(u), "+a"(v), "+a"(buf), "+d"(cnt)
                : "d"(g0), "d"(g1)
                : "d0", "d1", "cc", "memory"
            );
        }
    }
#else
    int i;
    if (u == v) {
        int16_t g = (int16_t)ga + (int16_t)gb;
        if (is_noise) for (i = 0; i < n; i++) buf[i] = (int16_t)(((int16_t)u[i] * g + 4) >> 3);
        else          for (i = 0; i < n; i++) buf[i] = (int16_t)((int16_t)u[i] * g);
    } else if (gb == 0) {
        int16_t g = (int16_t)ga;
        if (is_noise) for (i = 0; i < n; i++) buf[i] = (int16_t)(((int16_t)u[i] * g + 4) >> 3);
        else          for (i = 0; i < n; i++) buf[i] = (int16_t)((int16_t)u[i] * g);
    } else if (ga == 0) {
        int16_t g = (int16_t)gb;
        if (is_noise) for (i = 0; i < n; i++) buf[i] = (int16_t)(((int16_t)v[i] * g + 4) >> 3);
        else          for (i = 0; i < n; i++) buf[i] = (int16_t)((int16_t)v[i] * g);
    } else {
        int16_t g0 = (int16_t)ga, g1 = (int16_t)gb;
        if (is_noise) for (i = 0; i < n; i++) buf[i] = (int16_t)(((int16_t)u[i] * g0 + (int16_t)v[i] * g1 + 4) >> 3);
        else          for (i = 0; i < n; i++) buf[i] = (int16_t)((int16_t)u[i] * g0 + (int16_t)v[i] * g1);
    }
#endif
}

/* Build decimated (stride-2) scaled impulse buf[0..n-1] for 8 kHz native Zero (-7k) */
static __attribute__((noinline)) void z_build_buf_s2(const int8_t *u, const int8_t *v, uint8_t ga, uint8_t gb,
                                                     int n, int is_noise, int16_t *buf) {
#ifdef __m68k__
    int16_t cnt = (int16_t)(n - 1);
    if (u == v || gb == 0 || ga == 0) {
        const int8_t *src = (ga == 0 && u != v) ? v : u;
        int16_t g = (u == v) ? (int16_t)((int16_t)ga + (int16_t)gb) : (int16_t)((gb == 0) ? ga : gb);
        if (is_noise) {
            __asm__ __volatile__ (
                "1:\n\t"
                "move.b  (%0),%%d0\n\t"
                "addq.l  #2,%0\n\t"
                "ext.w   %%d0\n\t"
                "muls.w  %3,%%d0\n\t"
                "addq.w  #4,%%d0\n\t"
                "asr.w   #3,%%d0\n\t"
                "move.w  %%d0,(%1)+\n\t"
                "dbra    %2,1b\n\t"
                : "+a"(src), "+a"(buf), "+d"(cnt)
                : "d"(g)
                : "d0", "cc", "memory"
            );
        } else {
            __asm__ __volatile__ (
                "1:\n\t"
                "move.b  (%0),%%d0\n\t"
                "addq.l  #2,%0\n\t"
                "ext.w   %%d0\n\t"
                "muls.w  %3,%%d0\n\t"
                "move.w  %%d0,(%1)+\n\t"
                "dbra    %2,1b\n\t"
                : "+a"(src), "+a"(buf), "+d"(cnt)
                : "d"(g)
                : "d0", "cc", "memory"
            );
        }
    } else {
        int16_t g0 = (int16_t)ga, g1 = (int16_t)gb;
        if (is_noise) {
            __asm__ __volatile__ (
                "1:\n\t"
                "move.b  (%0),%%d0\n\t"
                "addq.l  #2,%0\n\t"
                "ext.w   %%d0\n\t"
                "muls.w  %4,%%d0\n\t"
                "move.b  (%1),%%d1\n\t"
                "addq.l  #2,%1\n\t"
                "ext.w   %%d1\n\t"
                "muls.w  %5,%%d1\n\t"
                "add.w   %%d1,%%d0\n\t"
                "addq.w  #4,%%d0\n\t"
                "asr.w   #3,%%d0\n\t"
                "move.w  %%d0,(%2)+\n\t"
                "dbra    %3,1b\n\t"
                : "+a"(u), "+a"(v), "+a"(buf), "+d"(cnt)
                : "d"(g0), "d"(g1)
                : "d0", "d1", "cc", "memory"
            );
        } else {
            __asm__ __volatile__ (
                "1:\n\t"
                "move.b  (%0),%%d0\n\t"
                "addq.l  #2,%0\n\t"
                "ext.w   %%d0\n\t"
                "muls.w  %4,%%d0\n\t"
                "move.b  (%1),%%d1\n\t"
                "addq.l  #2,%1\n\t"
                "ext.w   %%d1\n\t"
                "muls.w  %5,%%d1\n\t"
                "add.w   %%d1,%%d0\n\t"
                "move.w  %%d0,(%2)+\n\t"
                "dbra    %3,1b\n\t"
                : "+a"(u), "+a"(v), "+a"(buf), "+d"(cnt)
                : "d"(g0), "d"(g1)
                : "d0", "d1", "cc", "memory"
            );
        }
    }
#else
    int i;
    if (u == v) {
        int16_t g = (int16_t)ga + (int16_t)gb;
        if (is_noise) for (i = 0; i < n; i++) buf[i] = (int16_t)(((int16_t)u[i * 2] * g + 4) >> 3);
        else          for (i = 0; i < n; i++) buf[i] = (int16_t)((int16_t)u[i * 2] * g);
    } else if (gb == 0) {
        int16_t g = (int16_t)ga;
        if (is_noise) for (i = 0; i < n; i++) buf[i] = (int16_t)(((int16_t)u[i * 2] * g + 4) >> 3);
        else          for (i = 0; i < n; i++) buf[i] = (int16_t)((int16_t)u[i * 2] * g);
    } else if (ga == 0) {
        int16_t g = (int16_t)gb;
        if (is_noise) for (i = 0; i < n; i++) buf[i] = (int16_t)(((int16_t)v[i * 2] * g + 4) >> 3);
        else          for (i = 0; i < n; i++) buf[i] = (int16_t)((int16_t)v[i * 2] * g);
    } else {
        int16_t g0 = (int16_t)ga, g1 = (int16_t)gb;
        if (is_noise) for (i = 0; i < n; i++) buf[i] = (int16_t)(((int16_t)u[i * 2] * g0 + (int16_t)v[i * 2] * g1 + 4) >> 3);
        else          for (i = 0; i < n; i++) buf[i] = (int16_t)((int16_t)u[i * 2] * g0 + (int16_t)v[i * 2] * g1);
    }
#endif
}

/* Stamp symmetric shift==0 impulse buf[0..n-1] at center offset rad into linearized z_ring[512] */
static __attribute__((noinline)) void z_add_sym0_at(const int16_t *buf, int n, int rad, uint8_t negate) {
    uint16_t right = (uint16_t)(z_cursor + rad + 1);
    uint16_t left = (uint16_t)(right - 1);
#ifdef __m68k__
    int16_t *pl = z_ring + left + 1; /* pre-decrement -(a2) hits left, left-1, ... */
    int16_t *pr = z_ring + right;
    const int16_t *pb = buf;
    int16_t cnt = (int16_t)(n - 2);
    if (!negate) {
        __asm__ __volatile__ (
            "move.w  (%0)+,%%d0\n\t"
            "add.w   %%d0,(%2)\n\t"
            "bvc.s   1f\n\t"
            "bmi.s   2f\n\t"
            "move.w  #-32768,(%2)\n\t"
            "bra.s   1f\n\t"
            "2: move.w #32767,(%2)\n\t"
            "1: addq.l #2,%2\n\t"
            "3:\n\t"
            "move.w  (%0)+,%%d0\n\t"
            "add.w   %%d0,-(%1)\n\t"
            "bvc.s   4f\n\t"
            "bmi.s   5f\n\t"
            "move.w  #-32768,(%1)\n\t"
            "bra.s   4f\n\t"
            "5: move.w #32767,(%1)\n\t"
            "4:\n\t"
            "add.w   %%d0,(%2)\n\t"
            "bvc.s   6f\n\t"
            "bmi.s   7f\n\t"
            "move.w  #-32768,(%2)\n\t"
            "bra.s   6f\n\t"
            "7: move.w #32767,(%2)\n\t"
            "6: addq.l #2,%2\n\t"
            "dbra    %3,3b\n\t"
            : "+a"(pb), "+a"(pl), "+a"(pr), "+d"(cnt)
            : : "d0", "cc", "memory"
        );
    } else {
        __asm__ __volatile__ (
            "move.w  (%0)+,%%d0\n\t"
            "sub.w   %%d0,(%2)\n\t"
            "bvc.s   1f\n\t"
            "bmi.s   2f\n\t"
            "move.w  #-32768,(%2)\n\t"
            "bra.s   1f\n\t"
            "2: move.w #32767,(%2)\n\t"
            "1: addq.l #2,%2\n\t"
            "3:\n\t"
            "move.w  (%0)+,%%d0\n\t"
            "sub.w   %%d0,-(%1)\n\t"
            "bvc.s   4f\n\t"
            "bmi.s   5f\n\t"
            "move.w  #-32768,(%1)\n\t"
            "bra.s   4f\n\t"
            "5: move.w #32767,(%1)\n\t"
            "4:\n\t"
            "sub.w   %%d0,(%2)\n\t"
            "bvc.s   6f\n\t"
            "bmi.s   7f\n\t"
            "move.w  #-32768,(%2)\n\t"
            "bra.s   6f\n\t"
            "7: move.w #32767,(%2)\n\t"
            "6: addq.l #2,%2\n\t"
            "dbra    %3,3b\n\t"
            : "+a"(pb), "+a"(pl), "+a"(pr), "+d"(cnt)
            : : "d0", "cc", "memory"
        );
    }
#else
    int i;
    if (!negate) {
        z_ring[right] = z_sat_add(z_ring[right], buf[0]); right++;
        for (i = 1; i < n; ++i) {
            int16_t v = buf[i];
            z_ring[left]  = z_sat_add(z_ring[left],  v); left--;
            z_ring[right] = z_sat_add(z_ring[right], v); right++;
        }
    } else {
        z_ring[right] = z_sat_add(z_ring[right], (int16_t)(-buf[0])); right++;
        for (i = 1; i < n; ++i) {
            int16_t v = (int16_t)(-buf[i]);
            z_ring[left]  = z_sat_add(z_ring[left],  v); left--;
            z_ring[right] = z_sat_add(z_ring[right], v); right++;
        }
    }
#endif
}

/* Stamp periodic impulse into linearized z_ring[512] (rad = VR for 16kHz, Z_VR8 for 8kHz native) */
static __attribute__((noinline)) void z_stamp_periodic_ex(const uint8_t *a, const uint8_t *b, uint8_t mix,
                                                          uint8_t shift, int is_8k) {
    uint8_t ga = z_scaled(a[2], (uint8_t)(128 - mix));
    uint8_t gb = z_scaled(b[2], mix);
    if (!(ga | gb)) return;
    int16_t pbuf[VR + 1];
    const int8_t *u = (const int8_t *)(periodic + (uint16_t)a[0] * (VR + 1));
    const int8_t *v = (const int8_t *)(periodic + (uint16_t)b[0] * (VR + 1));
    int rad = is_8k ? Z_VR8 : VR;
    if (is_8k) z_build_buf_s2(u, v, ga, gb, Z_VR8 + 1, 0, pbuf);
    else       z_build_buf(u, v, ga, gb, VR + 1, 0, pbuf);
    if (shift == 0) {
        z_add_sym0_at(pbuf, rad + 1, rad, 0);
        return;
    }
    uint16_t right = (uint16_t)(z_cursor + rad + 1);
    uint16_t left = (uint16_t)(right - 1);
#ifdef __m68k__
    int16_t *pl = z_ring + left + 1;
    int16_t *pr = z_ring + right;
    const int16_t *pb = pbuf + 1;
    int16_t last = pbuf[0];
    int16_t cnt = (int16_t)(rad - 1);
    if (shift == 1) {
        __asm__ __volatile__ (
            "1:\n\t"
            "move.w  (%0)+,%%d1\n\t"
            "move.w  %3,%%d2\n\t"
            "sub.w   %%d1,%%d2\n\t"
            "addq.w  #2,%%d2\n\t"
            "asr.w   #2,%%d2\n\t"
            "move.w  %%d1,%%d0\n\t"
            "add.w   %%d2,%%d0\n\t"
            "add.w   %%d0,-(%1)\n\t"
            "bvc.s   2f\n\t"
            "bmi.s   3f\n\t"
            "move.w  #-32768,(%1)\n\t"
            "bra.s   2f\n\t"
            "3: move.w #32767,(%1)\n\t"
            "2:\n\t"
            "sub.w   %%d2,%3\n\t"
            "add.w   %3,(%2)\n\t"
            "bvc.s   4f\n\t"
            "bmi.s   5f\n\t"
            "move.w  #-32768,(%2)\n\t"
            "bra.s   4f\n\t"
            "5: move.w #32767,(%2)\n\t"
            "4: addq.l #2,%2\n\t"
            "move.w  %%d1,%3\n\t"
            "dbra    %4,1b\n\t"
            : "+a"(pb), "+a"(pl), "+a"(pr), "+d"(last), "+d"(cnt)
            : : "d0", "d1", "d2", "cc", "memory"
        );
    } else if (shift == 2) {
        __asm__ __volatile__ (
            "1:\n\t"
            "move.w  (%0)+,%%d1\n\t"
            "move.w  %3,%%d2\n\t"
            "sub.w   %%d1,%%d2\n\t"
            "addq.w  #2,%%d2\n\t"
            "asr.w   #2,%%d2\n\t"
            "add.w   %%d2,%%d2\n\t"
            "move.w  %%d1,%%d0\n\t"
            "add.w   %%d2,%%d0\n\t"
            "add.w   %%d0,-(%1)\n\t"
            "bvc.s   2f\n\t"
            "bmi.s   3f\n\t"
            "move.w  #-32768,(%1)\n\t"
            "bra.s   2f\n\t"
            "3: move.w #32767,(%1)\n\t"
            "2:\n\t"
            "sub.w   %%d2,%3\n\t"
            "add.w   %3,(%2)\n\t"
            "bvc.s   4f\n\t"
            "bmi.s   5f\n\t"
            "move.w  #-32768,(%2)\n\t"
            "bra.s   4f\n\t"
            "5: move.w #32767,(%2)\n\t"
            "4: addq.l #2,%2\n\t"
            "move.w  %%d1,%3\n\t"
            "dbra    %4,1b\n\t"
            : "+a"(pb), "+a"(pl), "+a"(pr), "+d"(last), "+d"(cnt)
            : : "d0", "d1", "d2", "cc", "memory"
        );
    } else if (shift == 3) {
        __asm__ __volatile__ (
            "1:\n\t"
            "move.w  (%0)+,%%d1\n\t"
            "move.w  %3,%%d2\n\t"
            "sub.w   %%d1,%%d2\n\t"
            "addq.w  #2,%%d2\n\t"
            "asr.w   #2,%%d2\n\t"
            "move.w  %%d2,%%d0\n\t"
            "add.w   %%d2,%%d2\n\t"
            "add.w   %%d0,%%d2\n\t"
            "move.w  %%d1,%%d0\n\t"
            "add.w   %%d2,%%d0\n\t"
            "add.w   %%d0,-(%1)\n\t"
            "bvc.s   2f\n\t"
            "bmi.s   3f\n\t"
            "move.w  #-32768,(%1)\n\t"
            "bra.s   2f\n\t"
            "3: move.w #32767,(%1)\n\t"
            "2:\n\t"
            "sub.w   %%d2,%3\n\t"
            "add.w   %3,(%2)\n\t"
            "bvc.s   4f\n\t"
            "bmi.s   5f\n\t"
            "move.w  #-32768,(%2)\n\t"
            "bra.s   4f\n\t"
            "5: move.w #32767,(%2)\n\t"
            "4: addq.l #2,%2\n\t"
            "move.w  %%d1,%3\n\t"
            "dbra    %4,1b\n\t"
            : "+a"(pb), "+a"(pl), "+a"(pr), "+d"(last), "+d"(cnt)
            : : "d0", "d1", "d2", "cc", "memory"
        );
    } else {
        __asm__ __volatile__ (
            "1:\n\t"
            "move.w  (%0)+,%%d1\n\t"
            "move.w  %3,%%d2\n\t"
            "sub.w   %%d1,%%d2\n\t"
            "addq.w  #2,%%d2\n\t"
            "asr.w   #2,%%d2\n\t"
            "asl.w   #2,%%d2\n\t"
            "move.w  %%d1,%%d0\n\t"
            "add.w   %%d2,%%d0\n\t"
            "add.w   %%d0,-(%1)\n\t"
            "bvc.s   2f\n\t"
            "bmi.s   3f\n\t"
            "move.w  #-32768,(%1)\n\t"
            "bra.s   2f\n\t"
            "3: move.w #32767,(%1)\n\t"
            "2:\n\t"
            "sub.w   %%d2,%3\n\t"
            "add.w   %3,(%2)\n\t"
            "bvc.s   4f\n\t"
            "bmi.s   5f\n\t"
            "move.w  #-32768,(%2)\n\t"
            "bra.s   4f\n\t"
            "5: move.w #32767,(%2)\n\t"
            "4: addq.l #2,%2\n\t"
            "move.w  %%d1,%3\n\t"
            "dbra    %4,1b\n\t"
            : "+a"(pb), "+a"(pl), "+a"(pr), "+d"(last), "+d"(cnt)
            : : "d0", "d1", "d2", "cc", "memory"
        );
    }
    int16_t tq = (int16_t)(last >> 2);
    int16_t tail = (shift == 1) ? tq : (shift == 2) ? (int16_t)(tq + tq) : (shift == 3) ? (int16_t)(tq + tq + tq) : (int16_t)(tq << 2);
    pl[-1] = z_sat_add(pl[-1], tail);
    pr[0]  = z_sat_add(pr[0],  (int16_t)(last - tail));
#else
    int16_t last = pbuf[0];
    int i;
    for (i = 1; i <= rad; ++i) {
        int16_t val = pbuf[i];
        int16_t q = (int16_t)((last - val + 2) >> 2);
        int16_t d = (shift == 1) ? q : (shift == 2) ? (int16_t)(q + q) : (shift == 3) ? (int16_t)(q + q + q) : (int16_t)(q << 2);
        z_ring[left]  = z_sat_add(z_ring[left],  (int16_t)(val + d)); left--;
        z_ring[right] = z_sat_add(z_ring[right], (int16_t)(last - d)); right++;
        last = val;
    }
    int16_t tq = (int16_t)(last >> 2);
    int16_t tail = (shift == 1) ? tq : (shift == 2) ? (int16_t)(tq + tq) : (shift == 3) ? (int16_t)(tq + tq + tq) : (int16_t)(tq << 2);
    z_ring[left]  = z_sat_add(z_ring[left],  tail);
    z_ring[right] = z_sat_add(z_ring[right], (int16_t)(last - tail));
#endif
}

/* 8 kHz native Zero synthesis step (16 samples / 2ms -> 8 ADPCM bytes, ~2x faster for 10 MHz X68000!) */
static __attribute__((noinline)) void z_sound_8k(const uint8_t *a, const uint8_t *b, uint8_t mix) {
    uint16_t pitch2 = (uint16_t)(((uint16_t)((z_pitch_q4 + 8) >> 4)) << 1);
    uint8_t ga_n = z_scaled(a[3], (uint8_t)(128 - mix));
    uint8_t gb_n = z_scaled(b[3], mix);
    int16_t nbuf[Z_UR8 + 1];
    int has_noise = (ga_n | gb_n) != 0;
    if (has_noise) {
        const int8_t *un = (const int8_t *)(aperiodic + (uint16_t)a[1] * (UR + 1));
        const int8_t *vn = (const int8_t *)(aperiodic + (uint16_t)b[1] * (UR + 1));
        z_build_buf_s2(un, vn, ga_n, gb_n, Z_UR8 + 1, 1, nbuf);
    }

    uint16_t c0 = z_cursor;
    uint8_t j, i;
    for (j = 0; j < 16; j = (uint8_t)(j + 8)) {
        z_seed ^= (uint16_t)(z_seed << 7);
        z_seed ^= (uint16_t)(z_seed >> 9);
        z_seed ^= (uint16_t)(z_seed << 8);
        uint8_t at = (uint8_t)(z_seed & 7);
        uint8_t neg = (uint8_t)((z_seed >> 8) & 1);
        for (i = 0; i < 8; ++i) {
            if (i == at && has_noise) z_add_sym0_at(nbuf, Z_UR8 + 1, Z_VR8, neg);
            z_phase = (uint16_t)(z_phase + pitch2);
            if (z_phase >= 8192) {
                z_phase = (uint16_t)(z_phase - 8192);
                uint16_t rem = (uint16_t)((z_phase << 2) + (pitch2 >> 1));
                uint8_t shift = 0;
                while (rem >= pitch2 && shift < 4) { rem = (uint16_t)(rem - pitch2); shift++; }
                z_stamp_periodic_ex(a, b, mix, shift, 1);
            }
            z_cursor++;
        }
    }

    const int16_t *sbuf = z_ring + c0;
    if (!z_skip_lead && !g_adpcm.nibble_hi && g_adpcm.out_bytes + 8 <= ADPCM_BUF_SIZE) {
        z_adpcm_enc_pairs_68k(sbuf, g_adpcm.buf + g_adpcm.out_bytes, 8, &g_adpcm.est, &g_adpcm.step_idx);
        g_adpcm.out_bytes += 8;
        z_samples += 16;
    } else {
        uint8_t out_k;
        for (out_k = 0; out_k < 16; out_k++) {
            int16_t x = sbuf[out_k];
            if (z_skip_lead) {
                if (x > -16 && x < 16) continue;
                if ((out_k & 1) != 0) { z_adpcm_push(0); z_samples++; }
                z_skip_lead = 0;
            }
            z_adpcm_push(z_scale_q7_to_s12(x));
            z_samples++;
        }
        if (!z_skip_lead && g_adpcm.nibble_hi) z_adpcm_push(0);
    }

    if (z_cursor >= 256) {
        memcpy(z_ring, z_ring + 256, 64 * sizeof(int16_t));
        memset(z_ring + 64, 0, 256 * sizeof(int16_t));
        z_cursor = (uint16_t)(z_cursor - 256);
    }
    z_flush_dma_chunk();
}

static __attribute__((noinline)) void z_sound(const uint8_t *a, const uint8_t *b, uint8_t mix) {
    if (z_fm_mode) { z_opm_step_2ms(a, b, mix, z_pitch_q4); return; }
    if (!z_upsample_2x) { z_sound_8k(a, b, mix); return; }
    uint8_t pitch = (uint8_t)((z_pitch_q4 + 8) >> 4);
    uint8_t ga_n = z_scaled(a[3], (uint8_t)(128 - mix));
    uint8_t gb_n = z_scaled(b[3], mix);
    int16_t nbuf[UR + 1];
    int has_noise = (ga_n | gb_n) != 0;
    if (has_noise) {
        const int8_t *un = (const int8_t *)(aperiodic + (uint16_t)a[1] * (UR + 1));
        const int8_t *vn = (const int8_t *)(aperiodic + (uint16_t)b[1] * (UR + 1));
        z_build_buf(un, vn, ga_n, gb_n, UR + 1, 1, nbuf);
    }

    uint16_t c0 = z_cursor;
    uint8_t j, i;
    for (j = 0; j < 32; j = (uint8_t)(j + Z_GAP)) {
        z_seed ^= (uint16_t)(z_seed << 7);
        z_seed ^= (uint16_t)(z_seed >> 9);
        z_seed ^= (uint16_t)(z_seed << 8);
        uint8_t at = (uint8_t)(z_seed & (Z_GAP - 1));
        uint8_t neg = (uint8_t)((z_seed >> 8) & 1);
        for (i = 0; i < Z_GAP; ++i) {
            if (i == at && has_noise) z_add_sym0_at(nbuf, UR + 1, VR, neg);
            z_phase = (uint16_t)(z_phase + pitch);
            if (z_phase >= 8192) {
                z_phase = (uint16_t)(z_phase - 8192);
                uint16_t rem = (uint16_t)((z_phase << 2) + (pitch >> 1));
                uint8_t shift = 0;
                while (rem >= pitch && shift < 4) { rem = (uint16_t)(rem - pitch); shift++; }
                z_stamp_periodic_ex(a, b, mix, shift, 0);
            }
            z_cursor++;
        }
    }

    /* Zero-copy batch ADPCM encode directly from linearized z_ring[c0..c0+31]! */
    const int16_t *sbuf = z_ring + c0;
    if (!z_skip_lead && !g_adpcm.nibble_hi && g_adpcm.out_bytes + 16 <= ADPCM_BUF_SIZE) {
        if (z_upsample_2x) {
            z_adpcm_enc_pairs_68k(sbuf, g_adpcm.buf + g_adpcm.out_bytes, 16, &g_adpcm.est, &g_adpcm.step_idx);
            g_adpcm.out_bytes += 16;
            z_samples += 32;
        } else if (!z_decim_phase) {
            int16_t dbuf[16];
            int k;
            for (k = 0; k < 16; k++) dbuf[k] = (int16_t)((sbuf[2 * k] + sbuf[2 * k + 1]) >> 1);
            z_adpcm_enc_pairs_68k(dbuf, g_adpcm.buf + g_adpcm.out_bytes, 8, &g_adpcm.est, &g_adpcm.step_idx);
            g_adpcm.out_bytes += 8;
            z_samples += 32;
        } else {
            goto slow_emit;
        }
    } else {
    slow_emit:
        {
            uint8_t out_k;
            for (out_k = 0; out_k < 32; out_k++) {
                int16_t x = sbuf[out_k];
                if (z_skip_lead) {
                    if (x > -16 && x < 16) continue;
                    if ((out_k & 1) != 0 && z_upsample_2x) {
                        z_adpcm_push(0);
                        z_samples++;
                    } else if (!z_upsample_2x) {
                        while ((32 - out_k) & 3) { z_adpcm_push(0); z_samples += 2; break; }
                    }
                    z_skip_lead = 0;
                }
                int16_t s = z_scale_q7_to_s12(x);
                if (z_upsample_2x) {
                    z_adpcm_push(s);
                } else {
                    if (!z_decim_phase) { z_decim_prev = s; z_decim_phase = 1; }
                    else { z_adpcm_push((int16_t)((z_decim_prev + s) >> 1)); z_decim_phase = 0; }
                }
                z_samples++;
            }
            if (!z_skip_lead) {
                if (g_adpcm.nibble_hi) z_adpcm_push(0);
                z_decim_phase = 0;
            }
        }
    }

    /* Slide active tail [256..367] back to [0..111] once every 8 calls (16 ms) */
    if (z_cursor >= 256) {
        memcpy(z_ring, z_ring + 256, 112 * sizeof(int16_t));
        memset(z_ring + 112, 0, 256 * sizeof(int16_t));
        z_cursor = (uint16_t)(z_cursor - 256);
    }
    z_flush_dma_chunk();
}

static int z_speed_pct = 100; /* Speech speed scale 50..400% (100=1.0x, 400=4.0x) */

static void z_speak_phone(void) {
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
        z_sound(a, b, (uint8_t)(t & 127));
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

static int synthesize_koyori_zero_x68k(const char *text, int upsample_2x, int stream_mode, int adpcm_mode, int g2p_mode) {
    static char dic_sjis[2048];
    static char g2p_utf8[2048];
    int used_g2p = (g2p_mode > 0 || (g2p_mode == 0 && should_use_awa_g2p(text)));
    if (used_g2p) {
        int force_g2p = (g2p_mode > 0);
        if (g_dic.loaded) {
            int rep = dic_preprocess_sjis(text, dic_sjis, (int)sizeof(dic_sjis));
            text = dic_sjis;
            if (rep > 0) force_g2p = 1;
        }
        g2p_to_koyori_utf8(text, g2p_utf8, (int)sizeof(g2p_utf8), force_g2p);
        if (g_verbose_g2p) print_koyori_g2p_sjis(g2p_utf8);
        text = g2p_utf8;
    }
    if (!z_parse_text(text)) {
        if (g2p_mode == 0 && !used_g2p) {
            g2p_to_koyori_utf8(text, g2p_utf8, (int)sizeof(g2p_utf8), 1);
            if (z_parse_text(g2p_utf8)) goto z_parsed_ok;
        }
        printf("Error: unsupported character or too many phonemes.\n");
        return -1;
    }
z_parsed_ok:
    memset(z_ring, 0, sizeof(z_ring));
    adpcm_init(&g_adpcm);
    z_seed = 2081;
    z_pitch_q4 = 154 * 16;
    z_phase = 0;
    z_previous = NULL;
    z_cursor = 0;
    z_samples = 0;
    z_skip_lead = 1;
    z_upsample_2x = upsample_2x;
    z_decim_phase = 0;
    z_decim_prev = 0;
    z_stream_mode = stream_mode;
    z_adpcm_mode = adpcm_mode;
    z_adpcm_chunk_bytes = upsample_2x ? 256 : 128; /* ~32.7ms per DMA chunk */
    g_stream_underruns = 0;
    g_stream_start_cs = 0;

#ifdef __m68k__
    g_rs.nchunks = 0;
    g_rs.started = 0;
    g_rs.chunk_off = 0;
    g_rs.chunk_frames = 0;
    g_rs.preroll_chunks = upsample_2x ? 2 : 4;
    g_rs.ts0 = _iocs_ontime();
    if (stream_mode) _iocs_adpcmmod(0);
#endif

    if (z_fm_mode) z_opm_start();

    uint8_t j, pending = 0, finished = 0;
    for (j = 0; j < WINDOW; ++j) z_context[j] = Z_PAUSE;
    for (j = WINDOW; j <= 2 * WINDOW; ++j) {
        z_context[j] = z_next_phone(&finished);
        if (!finished) pending++;
    }
    while (pending) {
        z_speak_phone();
        for (j = 0; j < 2 * WINDOW; ++j) z_context[j] = z_context[j + 1];
        z_context[2 * WINDOW] = z_next_phone(&finished);
        if (finished) pending--;
    }
    if (z_fm_mode) {
        z_opm_stop();
        return (z_fm_frames * 10 + 8) / 16;
    }
    uint8_t tail_n = upsample_2x ? (uint8_t)(2 * VR + 1) : (uint8_t)(2 * Z_VR8 + 1);
    for (j = 0; j < tail_n; ++j) {
        int16_t x = z_ring[z_cursor];
        z_ring[z_cursor++] = 0;
        if (!z_skip_lead) {
            z_adpcm_push(z_scale_q7_to_s12(x));
            z_samples++;
        }
    }
    adpcm_flush(&g_adpcm);

#ifdef __m68k__
    if (stream_mode) {
        uint32_t clen = g_adpcm.out_bytes - g_rs.chunk_off;
        if (clen > 0 && g_rs.nchunks < DMA_MAX_CHUNKS) {
            int nc = g_rs.nchunks;
            g_rs.chain[nc].addr = g_adpcm.buf + g_rs.chunk_off;
            g_rs.chain[nc].len  = (unsigned short)clen;
            g_rs.chain[nc].next = NULL;
            if (nc > 0) g_rs.chain[nc - 1].next = &g_rs.chain[nc];
            __asm__ __volatile__ ("" ::: "memory");
            if (!g_rs.started) {
                struct iocs_time ts1 = _iocs_ontime();
                g_stream_start_cs = ts1.sec - g_rs.ts0.sec;
                if (g_stream_start_cs < 0) g_stream_start_cs += 8640000;
                _iocs_adpcmlot(&g_rs.chain[0], adpcm_mode);
                g_rs.started = 1;
            } else if (_iocs_adpcmsns() == 0) {
                g_stream_underruns++;
                _iocs_adpcmlot(&g_rs.chain[nc], adpcm_mode);
            }
            g_rs.nchunks = nc + 1;
        }
        if (g_rs.started) {
            while (_iocs_adpcmsns() != 0) {}
        }
    }
#endif
    /* Return equivalent 16ms frame count (256 samples @ 16kHz, 128 @ 8kHz = 16ms) */
    return upsample_2x ? (int)((z_samples + 128U) >> 8) : (int)((z_samples + 64U) >> 7);
}

#endif /* KOYORI_ZERO_H */
