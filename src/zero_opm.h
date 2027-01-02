/*
 * zero_opm.h - YM2151 (OPM) Pure FM Voice Synthesizer for Koyori-TTS Zero (-fm)
 * Zero ADPCM, zero PCM waveform synthesis, <5% CPU load on 10 MHz X68000!
 *
 * v5b: 4-Formant Chowning continuous even/odd FM synthesis + Voiced Fricative Buzz (7ch: Ch 0-5 + Ch 7):
 *   Ch 0 (ALG 4): M1(dyn_bw1)->C1(F1_even), M2(dyn_bw2)->C2(F2_even)
 *   Ch 1 (ALG 4): M1(dyn_bw1)->C1(F1_odd),  M2(dyn_bw2)->C2(F2_odd)
 *   Ch 2 (ALG 4): M1(dyn_bw3)->C1(F3_even), M2(dyn_bw3)->C2(F3_odd)
 *   Ch 3 (ALG 7): C2(1*F0) fundamental body reinforcement
 *   Ch 4 (ALG 4): +1 octave (2*F0), M1/M2(MUL=0 -> 1*F0)->C1/C2(F4 even/odd up to 30*F0!)
 *   Ch 5 (ALG 4, FB=7): +1 oct, M1(FB=7)->C1 single-carrier voiced fricative buzz (z/j/dz)
 *   Ch 7 (ALG 7): C2 hardware noise (NE=1, NFRQ=12..31) with 2ms plosive peak-hold
 */
#ifndef ZERO_OPM_H
#define ZERO_OPM_H

#include <stdint.h>
#include "zero_opm_lut.h"

static int z_fm_mode = 0;
static int z_fm_formant_pct = 100; /* 50..150: 80=male, 100=female(default), 120=child */
static int z_fm_pitch_pct = 100;   /* 40..200: 55=male speech, 100=default */
static void (*z_opm_tick_hook)(uint32_t elapsed_cs) = NULL;
static uint8_t z_fm_sub = 0;
static int z_fm_frames = 0;
static int z_fm_v_acc = 0;
static int z_fm_n_peak = 0;
static int z_fm_vf_peak = 0;
static uint8_t z_fm_nfrq_peak = 26;
static uint8_t z_fm_vf_nfrq = 24;
static uint8_t z_opm_cache[256];
static uint8_t z_opm_valid[256];
#ifdef __m68k__
static int z_fm_next_cs = 0;
#endif

static inline void z_opm_write(uint8_t reg, uint8_t val) {
    if (z_opm_valid[reg] && z_opm_cache[reg] == val) return;
    z_opm_valid[reg] = 1;
    z_opm_cache[reg] = val;
#ifdef __m68k__
    _iocs_opmset((int)reg, (int)val);
#else
    (void)reg; (void)val;
#endif
}

static inline void z_opm_write_force(uint8_t reg, uint8_t val) {
    z_opm_valid[reg] = 1;
    z_opm_cache[reg] = val;
#ifdef __m68k__
    _iocs_opmset((int)reg, (int)val);
#else
    (void)reg; (void)val;
#endif
}

/* Slot register offsets: 0=M1(+0x00), 1=M2(+0x08), 2=C1(+0x10), 3=C2(+0x18) */
static void z_opm_init_ch_env(int ch, uint8_t rl_fb_con, uint8_t m_mul, uint8_t m1_tl, uint8_t m2_tl) {
    static const uint8_t SLOT_OFF[4] = { 0x00, 0x08, 0x10, 0x18 };
    int s;
    z_opm_write_force((uint8_t)(0x20 + ch), rl_fb_con);
    for (s = 0; s < 4; s++) {
        uint8_t op = (uint8_t)(SLOT_OFF[s] + ch);
        uint8_t tl = (s == 0) ? m1_tl : (s == 1) ? m2_tl : 127;
        uint8_t mul = (s <= 1) ? m_mul : 1;
        z_opm_write_force((uint8_t)(0x40 + op), mul);
        z_opm_write_force((uint8_t)(0x60 + op), tl);
        z_opm_write_force((uint8_t)(0x80 + op), 0x1F); /* AR=31 instant attack */
        z_opm_write_force((uint8_t)(0xA0 + op), 0x00); /* D1R=0 */
        z_opm_write_force((uint8_t)(0xC0 + op), 0x00); /* D2R=0 */
        z_opm_write_force((uint8_t)(0xE0 + op), 0x0F); /* SL=0, RR=15 */
    }
}

static void z_opm_start(void) {
    int ch;
    memset(z_opm_valid, 0, sizeof(z_opm_valid));
    z_opm_write_force(0x0F, 0x00);
    for (ch = 0; ch < 8; ch++) {
        z_opm_write_force(0x08, (uint8_t)ch);
    }
    /* Ch 0 & Ch 1 (ALG 4): M1->C1 (F1), M2->C2 (F2), dynamic bandwidth TLs */
    z_opm_init_ch_env(0, 0xC4, 1, 46, 36);
    z_opm_init_ch_env(1, 0xC4, 1, 46, 36);
    /* Ch 2 (ALG 4, FB=0): M1->C1 (F3_even), M2->C2 (F3_odd), smooth dynamic bandwidth TL */
    z_opm_init_ch_env(2, 0xC4, 1, 38, 38);
    /* Ch 3 (ALG 7): pure F0 fundamental on C2 */
    z_opm_init_ch_env(3, 0xC7, 1, 127, 127);
    /* Ch 4 (ALG 4, +1 oct = 2*F0): M1/M2 MUL=0 (0.5x = 1*F0!) -> C1/C2 (F4 even/odd) */
    z_opm_init_ch_env(4, 0xC4, 0, 38, 38);
    /* Ch 5 (ALG 4, FB=7, +1 oct): M1(FB=7) -> C1 single-carrier voiced fricative buzz */
    z_opm_init_ch_env(5, 0xFC, 1, 16, 127);
    z_opm_write_force(0x40 + 0x00 + 5, 1);  /* M1: 2*F0 chaotic FB=7 modulator */
    z_opm_write_force(0x40 + 0x10 + 5, 12); /* C1: ~4.0-5.8 kHz buzz carrier */
    /* Ch 7 (ALG 7): hardware noise on C2 */
    z_opm_init_ch_env(7, 0xC7, 1, 127, 127);
    z_opm_write_force(0x0F, 0x9C); /* NE=1, NFRQ=28 */

    for (ch = 0; ch <= 5; ch++) {
        z_opm_write_force((uint8_t)(0x28 + ch), 0x38);
        z_opm_write_force((uint8_t)(0x30 + ch), 0x00);
    }
    z_opm_write_force(0x2F, 0x38);
    z_opm_write_force(0x37, 0x00);

    /* Continuous key-on (all 4 slots on Ch 0,1,2,4,5; C2 on Ch 3,7) */
    z_opm_write_force(0x08, 0x78 | 0);
    z_opm_write_force(0x08, 0x78 | 1);
    z_opm_write_force(0x08, 0x78 | 2);
    z_opm_write_force(0x08, 0x40 | 3);
    z_opm_write_force(0x08, 0x78 | 4);
    z_opm_write_force(0x08, 0x78 | 5);
    z_opm_write_force(0x08, 0x40 | 7);

    z_fm_sub = 0;
    z_fm_frames = 0;
    z_fm_v_acc = 0;
    z_fm_n_peak = 0;
    z_fm_vf_peak = 0;
    z_fm_nfrq_peak = 26;
    z_fm_vf_nfrq = 24;
#ifdef __m68k__
    z_fm_next_cs = _iocs_ontime().sec;
#endif
}

static void z_opm_stop(void) {
    static const uint8_t CH_LIST[7] = { 0, 1, 2, 3, 4, 5, 7 };
    static const uint8_t SLOT_OFF[4] = { 0x00, 0x08, 0x10, 0x18 };
    int i, s;
    for (i = 0; i < 7; i++) {
        uint8_t ch = CH_LIST[i];
        for (s = 0; s < 4; s++) {
            z_opm_write_force((uint8_t)(0x60 + SLOT_OFF[s] + ch), 127);
        }
        z_opm_write_force(0x08, ch);
    }
    z_opm_write_force(0x0F, 0x00);
}

static inline uint8_t z_clamp_tl(int tl) {
    if (tl < 0) return 0;
    if (tl > 127) return 127;
    return (uint8_t)tl;
}

static inline void z_opm_set_formant_pair(int f_hz, int base_hz, int tl_common,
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

    z_opm_write((uint8_t)(0x40 + even_op), (uint8_t)mul_even);
    z_opm_write((uint8_t)(0x60 + even_op), z_clamp_tl(tl_even));
    z_opm_write((uint8_t)(0x40 + odd_op),  (uint8_t)mul_odd);
    z_opm_write((uint8_t)(0x60 + odd_op),  z_clamp_tl(tl_odd));
}

/* Called every 2ms from Koyori Zero's z_sound(); updates YM2151 every 10ms (100 Hz) */
static void z_opm_step_2ms(const uint8_t *a, const uint8_t *b, uint8_t mix, uint16_t pitch_q4) {
    uint8_t ga_v = (uint8_t)(((uint16_t)a[2] * (128 - mix) + 64) >> 7);
    uint8_t gb_v = (uint8_t)(((uint16_t)b[2] * mix + 64) >> 7);
    uint8_t ga_n = (uint8_t)(((uint16_t)a[3] * (128 - mix) + 64) >> 7);
    uint8_t gb_n = (uint8_t)(((uint16_t)b[3] * mix + 64) >> 7);
    int v_sum = (int)ga_v + (int)gb_v;
    int n_sum = (int)ga_n + (int)gb_n;

    if (z_fm_frames == 0 && !z_opm_tick_hook && v_sum == 0 && n_sum == 0) return; /* skip leading silence */

    z_fm_v_acc += v_sum;

    /* Peak-hold unvoiced consonant burst & voiced fricative buzz across all 5 sub-steps */
    {
        uint8_t cur_nfrq = (ga_n >= gb_n)
            ? Z_OPM_NFRQ[a[1] < Z_OPM_N_APER ? a[1] : 0]
            : Z_OPM_NFRQ[b[1] < Z_OPM_N_APER ? b[1] : 0];
        /* Unvoiced fricatives & plosives (s/sh/ch/t/k/p): strictly n_sum > v_sum */
        if (n_sum > 16 && n_sum > v_sum) {
            int net_n = n_sum - v_sum;
            if (net_n > z_fm_n_peak) {
                z_fm_n_peak = net_n;
                z_fm_nfrq_peak = cur_nfrq;
            }
        }
        /* Voiced fricative / affricate (z/j/dz): simultaneous voiced + strong aperiodic only */
        if (v_sum > 4 && n_sum > 14 && (n_sum << 1) > v_sum) {
            int vf = n_sum - (v_sum >> 1);
            if (vf > z_fm_vf_peak) {
                z_fm_vf_peak = vf;
                z_fm_vf_nfrq = cur_nfrq;
            }
        }
    }

    z_fm_sub++;
    if (z_fm_sub < 5) return; /* 5 * 2ms = 10ms = 1 _iocs_ontime() tick */
    z_fm_sub = 0;
    z_fm_frames++;

#ifdef __m68k__
    z_fm_next_cs++;
    if (z_fm_next_cs >= 8640000) z_fm_next_cs -= 8640000;
    for (;;) {
        int now = _iocs_ontime().sec;
        int diff = now - z_fm_next_cs;
        if (diff < -4320000) diff += 8640000;
        if (diff >= 0) break;
    }
#endif

    /* 1. Pitch F0 (Hz): z_pitch_q4 is Q4 phase-inc/sample at 16kHz mod 8192 -> Hz = pitch_q4 * 125 / 1024 */
    int f0_hz = (int)(((uint32_t)pitch_q4 * 125UL + 512UL) >> 10);
    if (z_fm_pitch_pct != 100) f0_hz = (f0_hz * z_fm_pitch_pct) / 100;
    if (f0_hz < 80) f0_hz = 80;
    else if (f0_hz > 590) f0_hz = 590;
    int kidx = (f0_hz - 80) >> 1;
    if (kidx > 255) kidx = 255;
    uint16_t kckf = Z_OPM_KCKF[kidx];
    uint8_t kc = (uint8_t)(kckf >> 8);
    uint8_t kf = (uint8_t)(kckf & 0xFF);
    /* +1 octave KC for Ch 4 (F4): clamp oct <= 7 */
    uint8_t kc_oct = ((kc & 0x70) < 0x70) ? (uint8_t)(kc + 0x10) : kc;

    /* 2. Voiced Formants (Ch 0, 1, 2, 3, 4) using 5-substep averaged voiced energy */
    int v_avg = (z_fm_v_acc + 2) / 5;
    z_fm_v_acc = 0;
    if (v_avg > 3) {
        int w_b = (int)mix;
        int w_a = 128 - w_b;
        const uint8_t *fa = Z_OPM_FORMANT[a[0] < Z_OPM_N_PER ? a[0] : 0];
        const uint8_t *fb = Z_OPM_FORMANT[b[0] < Z_OPM_N_PER ? b[0] : 0];
        int f_hz[4], f_tl[4], bw_tl[3];
        int k;
        for (k = 0; k < 3; k++) {
            f_hz[k]  = ((fa[k] * w_a + fb[k] * w_b + 64) >> 7) * 20;
            f_tl[k]  = (fa[4 + k] * w_a + fb[4 + k] * w_b + 64) >> 7;
            bw_tl[k] = (fa[8 + k] * w_a + fb[8 + k] * w_b + 64) >> 7;
        }
        f_hz[3] = ((fa[3] * w_a + fb[3] * w_b + 64) >> 7) * 25;
        f_tl[3] = (fa[7] * w_a + fb[7] * w_b + 64) >> 7;
        if (z_fm_formant_pct != 100) {
            for (k = 0; k < 4; k++) f_hz[k] = (f_hz[k] * z_fm_formant_pct) / 100;
        }

        int vg = v_avg + (v_avg << 1); /* 3x: preserves natural accent dynamics without clipping */
        if (vg > 255) vg = 255;
        int base_tl = (int)Z_OPM_GAIN_TL[vg] + 3;

        z_opm_write(0x28, kc);     z_opm_write(0x30, kf);
        z_opm_write(0x29, kc);     z_opm_write(0x31, kf);
        z_opm_write(0x2A, kc);     z_opm_write(0x32, kf);
        z_opm_write(0x2B, kc);     z_opm_write(0x33, kf);
        z_opm_write(0x2C, kc_oct); z_opm_write(0x34, kf);

        /* Dynamic per-prototype formant bandwidths on modulators M1/M2 */
        z_opm_write(0x60 + 0x00 + 0, z_clamp_tl(bw_tl[0]));
        z_opm_write(0x60 + 0x00 + 1, z_clamp_tl(bw_tl[0]));
        z_opm_write(0x60 + 0x08 + 0, z_clamp_tl(bw_tl[1]));
        z_opm_write(0x60 + 0x08 + 1, z_clamp_tl(bw_tl[1]));
        z_opm_write(0x60 + 0x00 + 2, z_clamp_tl(bw_tl[2]));
        z_opm_write(0x60 + 0x08 + 2, z_clamp_tl(bw_tl[2]));

        /* F1: Ch0 C1 (even) & Ch1 C1 (odd) */
        z_opm_set_formant_pair(f_hz[0], f0_hz, base_tl + f_tl[0], 0x10 + 0, 0x10 + 1);
        /* F2: Ch0 C2 (even) & Ch1 C2 (odd) */
        z_opm_set_formant_pair(f_hz[1], f0_hz, base_tl + f_tl[1], 0x18 + 0, 0x18 + 1);
        /* F3: Ch2 C1 (even) & Ch2 C2 (odd) */
        z_opm_set_formant_pair(f_hz[2], f0_hz, base_tl + f_tl[2] + 2, 0x10 + 2, 0x18 + 2);
        /* F4: Ch4 C1 (even) & Ch4 C2 (odd) at base 2*F0 */
        z_opm_set_formant_pair(f_hz[3], f0_hz << 1, base_tl + f_tl[3] + 7, 0x10 + 4, 0x18 + 4);
        /* F0 body: Ch3 C2 (extra chest warmth for male formant scaling) */
        z_opm_write(0x60 + 0x18 + 3, z_clamp_tl(base_tl + (z_fm_formant_pct < 90 ? 8 : 11)));
    } else {
        z_opm_write(0x60 + 0x10 + 0, 127);
        z_opm_write(0x60 + 0x18 + 0, 127);
        z_opm_write(0x60 + 0x10 + 1, 127);
        z_opm_write(0x60 + 0x18 + 1, 127);
        z_opm_write(0x60 + 0x10 + 2, 127);
        z_opm_write(0x60 + 0x18 + 2, 127);
        z_opm_write(0x60 + 0x18 + 3, 127);
        z_opm_write(0x60 + 0x10 + 4, 127);
        z_opm_write(0x60 + 0x18 + 4, 127);
    }

    /* 3. Voiced Fricative Buzz on Ch 5 (ALG 4, FB=7, +1 oct, single carrier C1) */
    if (z_fm_vf_peak > 4 && v_avg > 3) {
        int vfg = z_fm_vf_peak << 2;
        if (vfg > 255) vfg = 255;
        int vf_tl = (int)Z_OPM_GAIN_TL[vfg] + 24;
        /* Higher buzz center for 'z' (high NFRQ) vs 'j/ʑ' (mid NFRQ) */
        uint8_t c1_mul = (z_fm_vf_nfrq >= 27) ? 14 : 11;
        z_opm_write(0x2D, kc_oct);
        z_opm_write(0x35, kf);
        z_opm_write(0x40 + 0x10 + 5, c1_mul);
        z_opm_write(0x60 + 0x10 + 5, z_clamp_tl(vf_tl));
    } else {
        z_opm_write(0x60 + 0x10 + 5, 127);
    }
    z_fm_vf_peak = 0;

    /* 4. Unvoiced / Plosive / Fricative Hardware Noise on Ch 7 C2 */
    if (z_fm_n_peak > 0) {
        int ng = z_fm_n_peak > 255 ? 255 : z_fm_n_peak;
        z_opm_write(0x0F, (uint8_t)(0x80 | (z_fm_nfrq_peak & 0x1F)));
        z_opm_write(0x60 + 0x18 + 7, z_clamp_tl((int)Z_OPM_GAIN_TL[ng] + 24));
    } else {
        z_opm_write(0x60 + 0x18 + 7, 127);
    }
    z_fm_n_peak = 0;
    if (z_opm_tick_hook) z_opm_tick_hook((uint32_t)z_fm_frames);
}

#endif /* ZERO_OPM_H */
