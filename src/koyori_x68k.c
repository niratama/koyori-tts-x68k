/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * koyori_x68k.c - SHARP X68000 / X68000 Z / Z2 port of Koyori-TTS Pico (996 B)
 * Based on Koyori-TTS Pico (Copyright 2026 yossy and contributors) and
 * koyori-tts-pico-for-arduino / koyori-tts-pico-for-msx (Copyright 2026 ksasao).
 *
 * Zero <math.h>, zero floating point, zero malloc, MC68000 ASM MAC.
 * Supports Shift-JIS (Human68k), UTF-8, and Romaji input, with OKI MSM6258V ADPCM output.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __m68k__
#include <x68k/iocs.h>
#endif

#include "koyori_tables.h"
#include "awa_g2p_sjis.h"
#include "dic_g2p_sjis.h"

#define KOYORI_MAX_PHONES 254
#define ADPCM_BUF_SIZE    131072
#define DMA_MAX_CHUNKS    1024

/* ==========================================================================
 * OKI MSM6258V 4-bit ADPCM Encoder
 * ========================================================================== */
static const int16_t ADPCM_STEP[49] = {
      16,   17,   19,   21,   23,   25,   28,   31,   34,   37,
      41,   45,   50,   55,   60,   66,   73,   80,   88,   97,
     107,  118,  130,  143,  157,  173,  190,  209,  230,  253,
     279,  307,  337,  371,  408,  449,  494,  544,  598,  658,
     724,  796,  876,  963, 1060, 1166, 1282, 1411, 1552
};
static const int8_t ADPCM_DIFF[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

typedef struct {
    int16_t  est;
    int8_t   step_idx;
    uint8_t  nibble_hi;
    uint8_t  cur_byte;
    uint32_t out_bytes;
    uint8_t  buf[ADPCM_BUF_SIZE];
} AdpcmEnc;

static AdpcmEnc g_adpcm;

static void adpcm_init(AdpcmEnc *e) {
    e->est = 0; e->step_idx = 0; e->nibble_hi = 0; e->cur_byte = 0; e->out_bytes = 0;
}

static void adpcm_flush(AdpcmEnc *e) {
    if (e->nibble_hi && e->out_bytes < ADPCM_BUF_SIZE) {
        e->buf[e->out_bytes++] = e->cur_byte;
        e->nibble_hi = 0;
    }
}

/* Inline single-sample OKI MSM6258V ADPCM encode step taking 12-bit sample in [-2048..2047] */
#define ADPCM_ENCODE_NIBBLE12(s12_val, est_v, sidx_v, step_tbl, diff_tbl, code_out) do { \
    int16_t _diff = (s12_val) - (est_v); \
    uint8_t _code = 0; \
    if (_diff < 0) { _code = 8; _diff = (int16_t)(-_diff); } \
    int16_t _step = (step_tbl)[(sidx_v)]; \
    int16_t _delta = _step >> 3; \
    if (_diff >= _step) { _code |= 4; _diff = (int16_t)(_diff - _step); _delta = (int16_t)(_delta + _step); } \
    _step >>= 1; \
    if (_diff >= _step) { _code |= 2; _diff = (int16_t)(_diff - _step); _delta = (int16_t)(_delta + _step); } \
    _step >>= 1; \
    if (_diff >= _step) { _code |= 1; _delta = (int16_t)(_delta + _step); } \
    if (_code & 8) (est_v) = (int16_t)((est_v) - _delta); else (est_v) = (int16_t)((est_v) + _delta); \
    if ((est_v) > 2047) (est_v) = 2047; \
    else if ((est_v) < -2048) (est_v) = -2048; \
    (sidx_v) = (int8_t)((sidx_v) + (diff_tbl)[_code & 7]); \
    if ((sidx_v) < 0) (sidx_v) = 0; \
    else if ((sidx_v) > 48) (sidx_v) = 48; \
    (code_out) = _code; \
} while (0)

static inline int16_t sat16(int32_t x) {
    if (x > 32767) return 32767;
    if (x < -32768) return -32768;
    return (int16_t)x;
}

/* ==========================================================================
 * Koyori-TTS Pico Core Engine (Zero-float, 16ms/frame, 8kHz pulse-OLA)
 * ========================================================================== */
enum { pN = 0, pPAU = 1, pA = 2, pE = 7, pI = 13, pO = 21, pQ = 24, pU = 31, NONE = 255 };

static uint8_t  ph[KOYORI_MAX_PHONES];
static uint8_t  fl[KOYORI_MAX_PHONES];
static uint8_t  nph;
static int16_t  ring[256];
static int16_t  acc[24];
static int16_t  sacc[16], spac[6];
static uint8_t  specV[32], specU[32];
static int16_t  respV[57];
static int16_t  respU[29];
static int16_t  f0s;
static uint16_t pitchPhase, rng;
static uint8_t  maxLevel;

/* Pre-shifted byte-offset weight tables + 32 KB MUL_4B[1024][16] LUT (zero MULS.W!) */
static uint8_t WW_B6[16 * 16]; /* WW[0..14] (+ 1 zero row) packed as [6x16], [6x16], [4x16] */
static uint8_t WR_B6[16 * 16]; /* 3 blocks: [6x16], [6x16], [4x16] */
static uint8_t WO_B6[16 * 24]; /* 4 blocks: [6x16] x 4 */
static uint8_t EMB_OFF[560];
static int16_t MUL_4B[1024][16]; /* MUL_4B[x + 512][w + 8] = (int16_t)(x * w) */
static uint8_t LCOS256[256];     /* Mirrored LCOS[0..127] x 2 for zero-mask add.b wrap */
static uint8_t LCOS_NEG[256];    /* 1 if (a & 127) in [33..95], else 0 */
static int16_t respV_e[57], respV_o[56], respU_f[57]; /* Pre-mirrored responses */
static int g_tables_inited = 0;

static void init_weight_offsets(void) {
    int i, j, b, x, w;
    if (g_tables_inited) return;
    for (i = 0; i < 560; i++) EMB_OFF[i] = (uint8_t)((EMB[i] + 8) << 1);
    for (i = 0; i < 256; i++) {
        uint8_t a = (uint8_t)(i & 127);
        LCOS256[i] = LCOS[a];
        LCOS_NEG[i] = (uint8_t)((uint8_t)(a - 33) < 63 ? 1 : 0);
    }
    /* Pack WW[0..14] (15x16, padded to 16x16 with zero row) into [6x16], [6x16], [4x16] */
    {
        uint8_t *p = WW_B6;
        for (j = 0; j < 16; j++) for (i = 0; i < 6; i++)   *p++ = (uint8_t)(((j < 15 ? WW[j * 16 + i] : 0) + 8) << 1);
        for (j = 0; j < 16; j++) for (i = 6; i < 12; i++)  *p++ = (uint8_t)(((j < 15 ? WW[j * 16 + i] : 0) + 8) << 1);
        for (j = 0; j < 16; j++) for (i = 12; i < 16; i++) *p++ = (uint8_t)(((j < 15 ? WW[j * 16 + i] : 0) + 8) << 1);
    }
    /* Pack WR (16x16) into [6x16], [6x16], [4x16] for register-resident matvec */
    {
        uint8_t *p = WR_B6;
        for (j = 0; j < 16; j++) for (i = 0; i < 6; i++)  *p++ = (uint8_t)((WR[j * 16 + i]      + 8) << 1);
        for (j = 0; j < 16; j++) for (i = 6; i < 12; i++) *p++ = (uint8_t)((WR[j * 16 + i]      + 8) << 1);
        for (j = 0; j < 16; j++) for (i = 12; i < 16; i++) *p++ = (uint8_t)((WR[j * 16 + i]     + 8) << 1);
    }
    /* Pack WO (16x24) into 4 blocks of [6x16] */
    {
        uint8_t *p = WO_B6;
        for (b = 0; b < 4; b++)
            for (j = 0; j < 16; j++)
                for (i = 0; i < 6; i++)
                    *p++ = (uint8_t)((WO[j * 24 + b * 6 + i] + 8) << 1);
    }
    /* Precompute MUL_4B[x + 512][w + 8] = (int16_t)(x * w) for x in [-512..511], w in [-8..7] */
    for (x = -512; x < 512; x++) {
        int16_t *row = MUL_4B[x + 512];
        for (w = -8; w < 8; w++) row[w + 8] = (int16_t)(x * w);
    }
    g_tables_inited = 1;
}

static inline void build_mul16_tbl(int16_t tbl[16], int16_t x) {
    int16_t x2 = (int16_t)(x + x);
    int16_t x3 = (int16_t)(x2 + x);
    int16_t x4 = (int16_t)(x2 + x2);
    int16_t x5 = (int16_t)(x4 + x);
    int16_t x6 = (int16_t)(x4 + x2);
    int16_t x7 = (int16_t)(x6 + x);
    int16_t x8 = (int16_t)(x4 + x4);
    tbl[0]  = (int16_t)(-x8);
    tbl[1]  = (int16_t)(-x7);
    tbl[2]  = (int16_t)(-x6);
    tbl[3]  = (int16_t)(-x5);
    tbl[4]  = (int16_t)(-x4);
    tbl[5]  = (int16_t)(-x3);
    tbl[6]  = (int16_t)(-x2);
    tbl[7]  = (int16_t)(-x);
    tbl[8]  = 0;
    tbl[9]  = x;
    tbl[10] = x2;
    tbl[11] = x3;
    tbl[12] = x4;
    tbl[13] = x5;
    tbl[14] = x6;
    tbl[15] = x7;
}

/* Zero-MULS.W 4-bit LUT macCol for n=16 (uses precomputed MUL_4B when |x| < 512) */
static void macCol_off(int16_t *a, const uint8_t *w_off, int16_t x, uint8_t n) {
    if (x == 0) return;
    int16_t tbl_stk[16];
    const int16_t *tp;
    if (x >= -512 && x < 512) {
        tp = MUL_4B[x + 512];
    } else {
        build_mul16_tbl(tbl_stk, x);
        tp = tbl_stk;
    }
#ifdef __m68k__
    int16_t cnt = (int16_t)((n >> 2) - 1);
    int32_t idx = 0, tmp;
    __asm__ __volatile__ (
        "1:\n\t"
        "move.b  (%1)+,%4\n\t"
        "move.w  0(%2,%4.w),%5\n\t"
        "add.w   %5,(%0)+\n\t"
        "move.b  (%1)+,%4\n\t"
        "move.w  0(%2,%4.w),%5\n\t"
        "add.w   %5,(%0)+\n\t"
        "move.b  (%1)+,%4\n\t"
        "move.w  0(%2,%4.w),%5\n\t"
        "add.w   %5,(%0)+\n\t"
        "move.b  (%1)+,%4\n\t"
        "move.w  0(%2,%4.w),%5\n\t"
        "add.w   %5,(%0)+\n\t"
        "dbra    %3,1b\n\t"
        : "+a" (a), "+a" (w_off), "+a" (tp), "+d" (cnt), "+d" (idx), "=&d" (tmp)
        :
        : "cc", "memory"
    );
#else
    uint8_t i;
    for (i = 0; i < n; i++) {
        a[i] = (int16_t)(a[i] + tp[w_off[i] >> 1]);
    }
#endif
}

/* 6-wide register-resident matvec: out[0..5] += sum_{j=0..15} w6_16[j*6 + 0..5] * u[j] (22 cyc/MAC!) */
static void matvec_b6_16(int16_t *out6, const uint8_t *w6_16, const int16_t *u16) {
#ifdef __m68k__
    const void *args[4] = { out6, w6_16, u16, MUL_4B[512] };
    __asm__ __volatile__ (
        "movea.l %0,%%a0\n\t"
        "movem.l %%d2-%%d7/%%a2-%%a4,-(%%sp)\n\t"
        "movea.l 4(%%a0),%%a1\n\t"
        "movea.l 8(%%a0),%%a2\n\t"
        "movea.l 12(%%a0),%%a3\n\t"
        "movea.l (%%a0),%%a0\n\t"
        "move.w  (%%a0),%%d0\n\t"
        "move.w  2(%%a0),%%d1\n\t"
        "move.w  4(%%a0),%%d2\n\t"
        "move.w  6(%%a0),%%d3\n\t"
        "move.w  8(%%a0),%%d4\n\t"
        "move.w  10(%%a0),%%d5\n\t"
        "moveq   #15,%%d7\n\t"
        "1:\n\t"
        "move.w  (%%a2)+,%%d6\n\t"
        "beq.s   2f\n\t"
        "asl.w   #5,%%d6\n\t"
        "lea     0(%%a3,%%d6.w),%%a4\n\t"
        "moveq   #0,%%d6\n\t"
        "move.b  (%%a1)+,%%d6\n\t"
        "add.w   0(%%a4,%%d6.w),%%d0\n\t"
        "move.b  (%%a1)+,%%d6\n\t"
        "add.w   0(%%a4,%%d6.w),%%d1\n\t"
        "move.b  (%%a1)+,%%d6\n\t"
        "add.w   0(%%a4,%%d6.w),%%d2\n\t"
        "move.b  (%%a1)+,%%d6\n\t"
        "add.w   0(%%a4,%%d6.w),%%d3\n\t"
        "move.b  (%%a1)+,%%d6\n\t"
        "add.w   0(%%a4,%%d6.w),%%d4\n\t"
        "move.b  (%%a1)+,%%d6\n\t"
        "add.w   0(%%a4,%%d6.w),%%d5\n\t"
        "dbra    %%d7,1b\n\t"
        "bra.s   3f\n\t"
        "2:\n\t"
        "addq.l  #6,%%a1\n\t"
        "dbra    %%d7,1b\n\t"
        "3:\n\t"
        "move.w  %%d0,(%%a0)+\n\t"
        "move.w  %%d1,(%%a0)+\n\t"
        "move.w  %%d2,(%%a0)+\n\t"
        "move.w  %%d3,(%%a0)+\n\t"
        "move.w  %%d4,(%%a0)+\n\t"
        "move.w  %%d5,(%%a0)+\n\t"
        "movem.l (%%sp)+,%%d2-%%d7/%%a2-%%a4\n\t"
        :
        : "a" (args)
        : "d0", "d1", "a0", "a1", "cc", "memory"
    );
#else
    int j, i;
    for (j = 0; j < 16; j++, w6_16 += 6) {
        int16_t x = u16[j];
        if (!x) continue;
        const int16_t *tp = MUL_4B[x + 512];
        for (i = 0; i < 6; i++) out6[i] = (int16_t)(out6[i] + tp[w6_16[i] >> 1]);
    }
#endif
}

/* 4-wide register-resident matvec: out[0..3] += sum_{j=0..15} w4_16[j*4 + 0..3] * u[j] */
static void matvec_b4_16(int16_t *out4, const uint8_t *w4_16, const int16_t *u16) {
#ifdef __m68k__
    const void *args[4] = { out4, w4_16, u16, MUL_4B[512] };
    __asm__ __volatile__ (
        "movea.l %0,%%a0\n\t"
        "movem.l %%d2-%%d5/%%a2-%%a4,-(%%sp)\n\t"
        "movea.l 4(%%a0),%%a1\n\t"
        "movea.l 8(%%a0),%%a2\n\t"
        "movea.l 12(%%a0),%%a3\n\t"
        "movea.l (%%a0),%%a0\n\t"
        "move.w  (%%a0),%%d0\n\t"
        "move.w  2(%%a0),%%d1\n\t"
        "move.w  4(%%a0),%%d2\n\t"
        "move.w  6(%%a0),%%d3\n\t"
        "moveq   #15,%%d5\n\t"
        "1:\n\t"
        "move.w  (%%a2)+,%%d4\n\t"
        "beq.s   2f\n\t"
        "asl.w   #5,%%d4\n\t"
        "lea     0(%%a3,%%d4.w),%%a4\n\t"
        "moveq   #0,%%d4\n\t"
        "move.b  (%%a1)+,%%d4\n\t"
        "add.w   0(%%a4,%%d4.w),%%d0\n\t"
        "move.b  (%%a1)+,%%d4\n\t"
        "add.w   0(%%a4,%%d4.w),%%d1\n\t"
        "move.b  (%%a1)+,%%d4\n\t"
        "add.w   0(%%a4,%%d4.w),%%d2\n\t"
        "move.b  (%%a1)+,%%d4\n\t"
        "add.w   0(%%a4,%%d4.w),%%d3\n\t"
        "dbra    %%d5,1b\n\t"
        "bra.s   3f\n\t"
        "2:\n\t"
        "addq.l  #4,%%a1\n\t"
        "dbra    %%d5,1b\n\t"
        "3:\n\t"
        "move.w  %%d0,(%%a0)+\n\t"
        "move.w  %%d1,(%%a0)+\n\t"
        "move.w  %%d2,(%%a0)+\n\t"
        "move.w  %%d3,(%%a0)+\n\t"
        "movem.l (%%sp)+,%%d2-%%d5/%%a2-%%a4\n\t"
        :
        : "a" (args)
        : "d0", "d1", "a0", "a1", "cc", "memory"
    );
#else
    int j, i;
    for (j = 0; j < 16; j++, w4_16 += 4) {
        int16_t x = u16[j];
        if (!x) continue;
        const int16_t *tp = MUL_4B[x + 512];
        for (i = 0; i < 4; i++) out4[i] = (int16_t)(out4[i] + tp[w4_16[i] >> 1]);
    }
#endif
}

/* Small-n (n=2, 6) macCol using MULS.W */
static inline void macCol(int16_t *a, const int8_t *w, int16_t x, uint8_t n) {
    if (x == 0 || n == 0) return;
#ifdef __m68k__
    int16_t cnt = (int16_t)(n - 1);
    int32_t tmp;
    __asm__ __volatile__ (
        "1:\n\t"
        "move.b  (%1)+,%3\n\t"
        "ext.w   %3\n\t"
        "muls.w  %4,%3\n\t"
        "add.w   %3,(%0)+\n\t"
        "dbra    %2,1b\n\t"
        : "+a" (a), "+a" (w), "+d" (cnt), "=&d" (tmp)
        : "d" (x)
        : "cc", "memory"
    );
#else
    uint8_t i;
    for (i = 0; i < n; i++) {
        a[i] = (int16_t)(a[i] + (int16_t)((int32_t)w[i] * (int32_t)x));
    }
#endif
}

static inline int8_t tanhLookup(const int8_t *table, int16_t v) {
    uint8_t i;
    if (v < -4096) i = 0x80;
    else if (v >= 4096) i = 0x7F;
    else i = (uint8_t)(v >> 5);
    return table[i];
}

static inline void load16(int16_t *d, const int16_t *s, uint8_t n) {
    memcpy(d, s, (size_t)n * 2);
}

static inline const int8_t *embed(uint8_t p) { return EMB + (uint16_t)p * 16; }
static inline const uint8_t *embed_off(uint8_t p) { return EMB_OFF + (uint16_t)p * 16; }
static inline uint8_t phoneAt(uint8_t i) { return i < nph ? ph[i] : (uint8_t)pPAU; }

static void net(uint8_t i, uint8_t pos) {
    const uint8_t rev = (uint8_t)(63 - pos);
    const uint8_t pl = phoneAt((uint8_t)(i - 1)), pm = ph[i], pr = phoneAt((uint8_t)(i + 1));
    const int8_t *el = embed(pl), *er = embed(pr);
    const uint8_t *el_o = embed_off(pl), *em_o = embed_off(pm), *er_o = embed_off(pr);
    int16_t u[16], x0[16];
    uint8_t j, pass;

    memcpy(acc, sacc, sizeof sacc);
    int16_t kl = TKL[pos], kr = TKL[rev];
    const int16_t phase = (int16_t)(2 * (int16_t)pos - 63);
    for (j = 0; j < 6; j++) x0[j]     = (int16_t)((int16_t)(kl * (int16_t)el[j]) >> 4);
    for (j = 0; j < 6; j++) x0[6 + j] = (int16_t)((int16_t)(kr * (int16_t)er[j]) >> 4);
    x0[12] = (int16_t)(phase * 2);
    x0[13] = TL[pos];
    x0[14] = TL[rev];
    x0[15] = 0;
    matvec_b6_16(acc,      WW_B6,       x0);
    matvec_b6_16(acc + 6,  WW_B6 + 96,  x0);
    matvec_b4_16(acc + 12, WW_B6 + 192, x0);
    macCol_off(acc, el_o, TAL[pos], 16);
    macCol_off(acc, er_o, TAL[rev], 16);
    macCol_off(acc, em_o, TA0[pos], 16);
    for (j = 0; j < 16; j++) u[j] = tanhLookup(TANH1, acc[j]);
    for (pass = 0; pass < 4; pass++) {
        load16(acc, CC, 16);
        matvec_b6_16(acc,      WR_B6,       u);
        matvec_b6_16(acc + 6,  WR_B6 + 96,  u);
        matvec_b4_16(acc + 12, WR_B6 + 192, u);
        for (j = 0; j < 16; j++) u[j] = (int16_t)(u[j] + tanhLookup(TANH2, acc[j]));
    }
    load16(acc, CZ, 24);
    matvec_b6_16(acc,      WO_B6,       u);
    matvec_b6_16(acc + 6,  WO_B6 + 96,  u);
    matvec_b6_16(acc + 12, WO_B6 + 192, u);
    matvec_b6_16(acc + 18, WO_B6 + 288, u);
    int16_t pac[6];
    memcpy(pac, spac, sizeof pac);
    macCol(pac, WP + 23 * 6, (int16_t)(phase * 4), 6);
    for (j = 0; j < 6; j++) macCol(acc, WT + j * 2, (int16_t)(tanhLookup(TANHP, pac[j]) * K_TMUL), 2);
}

static int isVowel(uint8_t p) { return p == pA || p == pI || p == pU || p == pE || p == pO; }
static int isVoiceless(uint8_t p) {
    static const uint8_t t[] = {1, 5, 8, 11, 12, 15, 16, 22, 23, 24, 27, 28, 29, 30};
    uint8_t i;
    for (i = 0; i < sizeof t; i++) if (t[i] == p) return 1;
    return 0;
}
static int16_t ratio_q8(uint8_t a, uint8_t b) { return (int16_t)((((uint16_t)a << 8) / b) * 2 - 256); }
static int16_t edge_q8(uint8_t d) {
    static const uint8_t t[] = {0, 205, 154, 102, 51};
    return d == 1 ? 256 : (d > 5 ? 0 : (int16_t)t[d - 1]);
}

static void setPhone(uint8_t i) {
    const uint8_t l = phoneAt((uint8_t)(i - 1)), c = ph[i], r = phoneAt((uint8_t)(i + 1)), flags = fl[i];
    int16_t f[23], *q = f;
    const uint8_t near[3] = {l, c, r};
    uint8_t j, k;
    for (j = 0; j < 3; j++) {
        const int8_t *e = embed(near[j]);
        for (k = 0; k < 3; k++) *q++ = EF[e[k] + 8];
    }
    uint8_t b = 1, e = 1;
    for (k = i; k && ph[k - 1] != pPAU; k--) b++;
    for (k = (uint8_t)(i + 1); k < nph && ph[k] != pPAU; k++) e++;
    *q++ = ratio_q8(b, (uint8_t)(b + e));
    *q++ = ratio_q8(i, nph);
    *q++ = edge_q8(b);
    *q++ = edge_q8(e);
    for (k = 0; k < 6; k++) *q++ = ((flags >> k) & 1) ? 256 : 0;
    int vowel = isVowel(c);
    int mute = (c == pI || c == pU) && isVoiceless(l) && isVoiceless(r);
    *q++ = vowel ? 256 : 0;
    *q++ = mute ? 256 : 0;
    *q++ = (vowel && l == c) ? 256 : 0;
    *q++ = (vowel && r == c) ? 256 : 0;
    load16(spac, CQ, 6);
    for (j = 0; j < 23; j++) macCol(spac, WP + j * 6, f[j], 6);
    load16(sacc, CB, 16);
    if (vowel) macCol(sacc, WW + 15 * 16, 128, 16);
    if (mute) macCol(sacc, WW + 16 * 16, 128, 16);
    if (flags & 1) macCol(sacc, WW + 17 * 16, 128, 16);
}

static inline uint8_t subSat(uint8_t a, uint8_t b) { return a > b ? (uint8_t)(a - b) : 0; }
static inline uint8_t lerp16(uint8_t a, uint8_t b, uint8_t t) {
    return (uint8_t)((a * 16 + ((int16_t)b - (int16_t)a) * (int16_t)t) >> 4);
}

static int16_t cosSum(const uint8_t *s, uint8_t angle, uint8_t step, uint8_t n) {
#ifdef __m68k__
    int16_t sum = 0;
    const uint8_t *lcos = LCOS256;
    const uint8_t *expt = EXPT;
    const uint8_t *lneg = LCOS_NEG;
    int16_t cnt = (int16_t)(n - 1);
    uint16_t ang = (uint16_t)(angle & 127);
    uint16_t stp = (uint16_t)step;
    uint16_t t = 0, e = 0;
    __asm__ __volatile__ (
        "1:\n\t"
        "move.b  (%1)+,%5\n\t"
        "add.b   0(%2,%4.w),%5\n\t"
        "bcc.s   2f\n\t"
        "move.b  0(%3,%5.w),%6\n\t"
        "tst.b   0(%9,%4.w)\n\t"
        "bne.s   3f\n\t"
        "add.w   %6,%0\n\t"
        "bra.s   2f\n\t"
        "3:\n\t"
        "sub.w   %6,%0\n\t"
        "2:\n\t"
        "add.b   %8,%4\n\t"
        "dbra    %7,1b\n\t"
        : "+d" (sum), "+a" (s), "+a" (lcos), "+a" (expt), "+d" (ang), "+d" (t), "+d" (e), "+d" (cnt)
        : "d" (stp), "a" (lneg)
        : "cc"
    );
    return sum;
#else
    int16_t sum = 0;
    do {
        uint8_t a = angle & 127;
        uint8_t v = *s++;
        uint8_t t = (uint8_t)(v + LCOS[a]);
        if (t < v) {
            uint8_t e = EXPT[t];
            if ((uint8_t)(a - 33) < 63) sum = (int16_t)(sum - e);
            else sum = (int16_t)(sum + e);
        }
        angle = (uint8_t)(angle + step);
    } while (--n);
    return sum;
#endif
}

static void storeResponse(int16_t *out, uint8_t k, int16_t v, int8_t up, uint8_t step) {
    if (up > 0) v = (int16_t)(v << up);
    else if (up < 0) v = (int16_t)(v >> (-up));
    if (k >= 48) v >>= 1;
    out[step == 2 ? (k >> 1) : k] = v;
}

static int response(uint8_t *s, int16_t *out, uint8_t step) {
    uint8_t mx = 0, i, n;
    for (i = 0; i < 32; i++) if (s[i] > mx) mx = s[i];
    if (maxLevel >= 64 && maxLevel - 64 >= mx) return 0;
    maxLevel = mx;
    const uint8_t shift = (uint8_t)(15 - (mx >> 4));
    if (shift >= 14) return 0;
    const uint8_t add = (uint8_t)(shift * 16);
    for (i = 0; i < 32; i++) s[i] = (uint8_t)(s[i] + add);
    int16_t eb[33];
    for (n = 0; n < 9; n = (uint8_t)(n + step)) {
        int16_t p = cosSum(s + 24, (uint8_t)(4 * n), (uint8_t)(8 * n), 4);
        int16_t q = cosSum(s + 28, (uint8_t)(8 * n), (uint8_t)(8 * n), 4);
        eb[n] = (int16_t)(q + p);
        eb[16 - n] = (int16_t)(q - p);
    }
    for (n = 0; n < 17; n = (uint8_t)(n + step)) {
        int16_t d = cosSum(s + 16, (uint8_t)(2 * n), (uint8_t)(4 * n), 8);
        int16_t e = eb[n];
        eb[n] = (int16_t)(e + d);
        eb[32 - n] = (int16_t)(e - d);
    }
    const int8_t up = (int8_t)(4 - shift);
    for (n = 0; n < 33; n = (uint8_t)(n + step)) {
        int16_t d = cosSum(s, n, (uint8_t)(2 * n), 16);
        int16_t e = eb[n];
        storeResponse(out, n, (int16_t)(e + d), up, step);
        if (n >= 8) storeResponse(out, (uint8_t)(64 - n), (int16_t)(e - d), up, step);
    }
    return 1;
}

static void spectrum(void) {
    uint8_t i, j, k;
    f0s = (int16_t)((acc[1] >> 1) + (f0s >> 1));
    uint8_t g[3], lev[19];
    for (i = 0; i < 3; i++) {
        int16_t v = (int16_t)(acc[2 + i] + (acc[2 + i] >> 4) + 2048);
        g[i] = v < 0 ? 0 : (v >= 4096 ? 64 : (uint8_t)(v >> 6));
    }
    for (j = 0; j < 19; j++) {
        int16_t c = acc[5 + j], l = j ? acc[4 + j] : c, r = j < 18 ? acc[6 + j] : c;
        int16_t v = (int16_t)(((c >> 2) * 11 + l + r) >> 1), d = v >> 2;
        v = (int16_t)(v + d + (d >> 2));
        int16_t a = (int16_t)((v >> 7) + 85);
        lev[j] = a < 0 ? 0 : (a > 255 ? 250 : (uint8_t)a);
    }
    if (g[0] >= 32) { lev[0] += 2; lev[1] += 5; lev[2] += 4; lev[3] += 1; }
    const uint8_t *t = BINT;
    for (k = 0; k < 32; k++, t += 5) {
        uint8_t idx_j = t[0], b = t[2], slot = t[4];
        uint8_t v = lerp16(lev[idx_j], lev[idx_j + 1], t[1]);
        uint8_t gv = lerp16(g[b], g[b + 1], t[3]);
        specV[slot] = subSat(v, LGT[gv]);
        specU[slot] = subSat(subSat(v, LGT[64 - gv]), 14);
    }
    specV[0] = subSat(specV[0], 11);
    specU[0] = subSat(specU[0], 11);
    specV[31] = subSat(specV[31], 16);
    specU[31] = subSat(specU[31], 16);
}

static void mirror_respV(void) {
    int i;
    for (i = 0; i < 28; i++) respV_e[i] = respV[56 - i * 2];
    for (i = 0; i < 29; i++) respV_e[28 + i] = respV[i * 2];
    for (i = 0; i < 28; i++) respV_o[i] = respV[55 - i * 2];
    for (i = 0; i < 28; i++) respV_o[28 + i] = respV[1 + i * 2];
}

static void mirror_respU(void) {
    int i;
    for (i = 0; i < 28; i++) respU_f[i] = respU[28 - i];
    for (i = 0; i < 29; i++) respU_f[28 + i] = respU[i];
}

static inline void vec_add56_68k(int16_t *dst, const int16_t *src) {
#ifdef __m68k__
    int16_t cnt = 13;
    int16_t t;
    __asm__ __volatile__ (
        "1:\n\t"
        "move.w  (%1)+,%3\n\t"
        "add.w   %3,(%0)+\n\t"
        "move.w  (%1)+,%3\n\t"
        "add.w   %3,(%0)+\n\t"
        "move.w  (%1)+,%3\n\t"
        "add.w   %3,(%0)+\n\t"
        "move.w  (%1)+,%3\n\t"
        "add.w   %3,(%0)+\n\t"
        "dbra    %2,1b\n\t"
        : "+a" (dst), "+a" (src), "+d" (cnt), "=&d" (t)
        :
        : "cc", "memory"
    );
#else
    int i;
    for (i = 0; i < 56; i++) dst[i] += src[i];
#endif
}

static inline void vec_sub56_68k(int16_t *dst, const int16_t *src) {
#ifdef __m68k__
    int16_t cnt = 13;
    int16_t t;
    __asm__ __volatile__ (
        "1:\n\t"
        "move.w  (%1)+,%3\n\t"
        "sub.w   %3,(%0)+\n\t"
        "move.w  (%1)+,%3\n\t"
        "sub.w   %3,(%0)+\n\t"
        "move.w  (%1)+,%3\n\t"
        "sub.w   %3,(%0)+\n\t"
        "move.w  (%1)+,%3\n\t"
        "sub.w   %3,(%0)+\n\t"
        "dbra    %2,1b\n\t"
        : "+a" (dst), "+a" (src), "+d" (cnt), "=&d" (t)
        :
        : "cc", "memory"
    );
#else
    int i;
    for (i = 0; i < 56; i++) dst[i] -= src[i];
#endif
}

static inline void vec_add_n(int16_t *dst, const int16_t *src, int n) {
#ifdef __m68k__
    if (n <= 0) return;
    int16_t cnt = (int16_t)(n - 1);
    int16_t t;
    __asm__ __volatile__ (
        "1:\n\t"
        "move.w  (%1)+,%3\n\t"
        "add.w   %3,(%0)+\n\t"
        "dbra    %2,1b\n\t"
        : "+a" (dst), "+a" (src), "+d" (cnt), "=&d" (t)
        :
        : "cc", "memory"
    );
#else
    int i;
    for (i = 0; i < n; i++) dst[i] += src[i];
#endif
}

static inline void vec_sub_n(int16_t *dst, const int16_t *src, int n) {
#ifdef __m68k__
    if (n <= 0) return;
    int16_t cnt = (int16_t)(n - 1);
    int16_t t;
    __asm__ __volatile__ (
        "1:\n\t"
        "move.w  (%1)+,%3\n\t"
        "sub.w   %3,(%0)+\n\t"
        "dbra    %2,1b\n\t"
        : "+a" (dst), "+a" (src), "+d" (cnt), "=&d" (t)
        :
        : "cc", "memory"
    );
#else
    int i;
    for (i = 0; i < n; i++) dst[i] -= src[i];
#endif
}

static inline void addPulse(uint8_t at, int half) {
    if (!half) {
        if (at <= 199) {
            vec_add56_68k(ring + at, respV_e);
            ring[at + 56] += respV_e[56];
        } else {
            int n1 = 256 - at;
            vec_add_n(ring + at, respV_e, n1);
            vec_add_n(ring, respV_e + n1, 57 - n1);
        }
    } else {
        at++;
        if (at <= 200) {
            vec_add56_68k(ring + at, respV_o);
        } else {
            int n1 = 256 - at;
            vec_add_n(ring + at, respV_o, n1);
            vec_add_n(ring, respV_o + n1, 56 - n1);
        }
    }
}

static inline void addNoise(uint8_t at, int neg) {
    if (at <= 199) {
        if (!neg) {
            vec_add56_68k(ring + at, respU_f);
            ring[at + 56] += respU_f[56];
        } else {
            vec_sub56_68k(ring + at, respU_f);
            ring[at + 56] -= respU_f[56];
        }
    } else {
        int n1 = 256 - at;
        if (!neg) {
            vec_add_n(ring + at, respU_f, n1);
            vec_add_n(ring, respU_f + n1, 57 - n1);
        } else {
            vec_sub_n(ring + at, respU_f, n1);
            vec_sub_n(ring, respU_f + n1, 57 - n1);
        }
    }
}

static void overlapAdd(uint8_t base, int voiced, int unvoiced) {
    int16_t i = (int16_t)((f0s >> 7) - K_PMIN);
    if (i < 0) i = 0;
    if (i > K_PMAX - K_PMIN) i = K_PMAX - K_PMIN;
    const uint16_t period = PERT[i];
    for (; !(pitchPhase & 0x8000); pitchPhase = (uint16_t)(pitchPhase + period)) {
        if (!voiced) continue;
        uint16_t q = (uint16_t)(pitchPhase + 64);
        addPulse((uint8_t)(base + (uint8_t)(q >> 8)), (q & 0x80) != 0);
    }
    pitchPhase &= 0x7FFF;
    if (!unvoiced) return;
    uint8_t n;
    for (n = 0; n < 128; n = (uint8_t)(n + 8)) {
        rng ^= (uint16_t)(rng << 7);
        rng ^= (uint16_t)(rng >> 9);
        rng ^= (uint16_t)(rng << 8);
        uint8_t h = (uint8_t)(rng >> 8);
        addNoise((uint8_t)(base + n + (h & 7)), (h & 0x20) != 0);
    }
}

/* ==========================================================================
 * Frontend Parser (Shift-JIS CP932 + UTF-8 + ASCII Romaji)
 * ========================================================================== */
static const uint8_t *g_src;
static uint8_t mora, topMora, phrase0, lastVowel;
static int groupOpen;
enum { KANA0 = 0x80, BAD = 1 };

static uint8_t peekChar(uint8_t *len_out) {
    uint8_t c = g_src[0];
    *len_out = 1;
    if (c == 0) return 0;
    if (c < 0x80) return (c >= 'A' && c <= 'Z') ? (uint8_t)(c | 0x20) : c;

    /* 1. Try UTF-8 3-byte Japanese (0xE3..0xEF followed by two 0x80..0xBF bytes) */
    if ((c & 0xF0) == 0xE0 && (g_src[1] & 0xC0) == 0x80 && (g_src[2] & 0xC0) == 0x80) {
        *len_out = 3;
        uint16_t u = (uint16_t)(((uint16_t)(c & 15) << 12) | ((uint16_t)(g_src[1] & 63) << 6) | (g_src[2] & 63));
        if (u >= 0x30A1 && u <= 0x30F6) u = (uint16_t)(u - 0x60);
        if (u >= 0x3041 && u <= 0x3096) return (uint8_t)(KANA0 + (u - 0x3041));
        switch (u) {
            case 0x3000: case 0x30FB: case 0xFF0F: return ' ';
            case 0x3001: case 0xFF0C: return ',';
            case 0x3002: case 0xFF01: case 0xFF0E: return '.';
            case 0xFF1F: return '?';
            case 0x30FC: return '-';
            case 0x2193: return '^';
        }
        return BAD;
    }

    /* 2. Shift-JIS (CP932) 2-byte characters */
    uint8_t c1 = g_src[1];
    if (c1 == 0) return BAD;
    *len_out = 2;
    if (c == 0x82 && c1 >= 0x9F && c1 <= 0xF1) {
        /* Hiragana: ぁ(829F)..ん(82F1) -> U+3041..U+3093 */
        return (uint8_t)(KANA0 + (c1 - 0x9F));
    }
    if (c == 0x83 && c1 >= 0x40 && c1 <= 0x96 && c1 != 0x7F) {
        /* Katakana: ァ(8340)..ヶ(8396) (0x7F skipped in SJIS) -> U+3041..U+3096 */
        uint8_t idx = (uint8_t)((c1 >= 0x80) ? (c1 - 0x41) : (c1 - 0x40));
        if (idx <= 85) return (uint8_t)(KANA0 + idx);
    }
    if (c == 0x81) {
        switch (c1) {
            case 0x40: case 0x45: case 0x5E: return ' ';  /* 　 ・ ／ */
            case 0x41: case 0x43: return ',';             /* 、 ， */
            case 0x42: case 0x44: case 0x49: return '.';  /* 。 ． ！ */
            case 0x48: return '?';                        /* ？ */
            case 0x5B: return '-';                        /* ー */
            case 0xAB: return '^';                        /* ↓ */
        }
    }
    return BAD;
}

static uint8_t nextIs(void) { uint8_t n; return peekChar(&n); }
static void skipChar(void) { uint8_t n; peekChar(&n); g_src += n; }

static int addPhone(uint8_t p, uint8_t f) {
    if (nph >= KOYORI_MAX_PHONES) return 0;
    ph[nph] = p;
    fl[nph++] = f;
    return 1;
}

static int addMora(uint8_t c, uint8_t v) {
    if (!groupOpen) {
        groupOpen = 1;
        if (!addPhone(pPAU, 2)) return 0;
    }
    if (!mora) phrase0 = nph;
    mora++;
    lastVowel = v;
    return (c == NONE || addPhone(c, mora)) && addPhone(v, mora);
}

static void endPhrase(void) {
    if (!mora) return;
    const uint8_t top = topMora ? topMora : mora;
    uint8_t i;
    for (i = phrase0; i < nph; i++) {
        uint8_t d = fl[i], e = 0;
        if (d == mora) e |= 16;
        if (d == 1) e |= 8;
        if (d == top) e |= 3;
        else if (d > top) { if (d == top + 1) e |= 4; }
        else if (d != 1) e |= 1;
        fl[i] = e;
    }
    mora = topMora = 0;
    lastVowel = NONE;
}

static void endGroup(int question) {
    endPhrase();
    if (question && groupOpen) {
        uint8_t i;
        for (i = phrase0; i < nph; i++) fl[i] |= 32;
    }
    groupOpen = 0;
}

static uint8_t romajiVowel(uint8_t c) {
    switch (c) { case 'a': return pA; case 'i': return pI; case 'u': return pU; case 'e': return pE; case 'o': return pO; }
    return NONE;
}

static int romaji(uint8_t a) {
    uint8_t v = romajiVowel(a);
    if (v != NONE) return addMora(NONE, v);
    uint8_t b = nextIs();
    if (a == 'n' && b != 'y' && romajiVowel(b) == NONE) {
        if (b == '\'') skipChar();
        return addMora(NONE, pN);
    }
    if (a != 'n' && (a == b || (a == 't' && b == 'c'))) return addMora(NONE, pQ);
    static const uint8_t two[] = {
        's','h',28,'c','h',5,'t','s',30,'k','y',16,'g','y',10,'n','y',20,
        'h','y',12,'b','y',4,'p','y',23,'m','y',18,'r','y',26,'j','y',14,'s','y',28,'t','y',5,'z','y',14
    };
    static const uint8_t one[] = {
        'k',15,'s',27,'t',29,'n',19,'h',11,'m',17,'y',33,'r',25,'l',25,'w',32,
        'g',9,'z',34,'d',6,'b',3,'v',3,'p',22,'f',8,'j',14
    };
    static const uint8_t fix[] = {27,pI,28, 29,pI,5, 29,pU,30, 11,pU,8, 34,pI,14, 32,pO,NONE};
    uint8_t c = NONE, i;
    for (i = 0; i < sizeof two; i += 3)
        if (two[i] == a && two[i + 1] == b) { c = two[i + 2]; skipChar(); break; }
    if (c == NONE) for (i = 0; i < sizeof one; i += 2) if (one[i] == a) { c = one[i + 1]; break; }
    if (c == NONE) return 0;
    v = romajiVowel(nextIs());
    if (v == NONE) return 0;
    skipChar();
    for (i = 0; i < sizeof fix; i += 3)
        if (fix[i] == c && fix[i + 1] == v) { c = fix[i + 2]; break; }
    return addMora(c, v);
}

#define ROW(c) c,pA,c,pI,c,pU,c,pE,c,pO
static const uint8_t KANA[] = {
    NONE,pA,NONE,pA,NONE,pI,NONE,pI,NONE,pU,NONE,pU,NONE,pE,NONE,pE,NONE,pO,NONE,pO,
    15,pA,9,pA,15,pI,9,pI,15,pU,9,pU,15,pE,9,pE,15,pO,9,pO,
    27,pA,34,pA,28,pI,14,pI,27,pU,34,pU,27,pE,34,pE,27,pO,34,pO,
    29,pA,6,pA,5,pI,14,pI,NONE,pQ,30,pU,34,pU,29,pE,6,pE,29,pO,6,pO,
    ROW(19),
    11,pA,3,pA,22,pA,11,pI,3,pI,22,pI,8,pU,3,pU,22,pU,11,pE,3,pE,22,pE,11,pO,3,pO,22,pO,
    ROW(17),
    33,pA,33,pA,33,pU,33,pU,33,pO,33,pO,
    ROW(25),
    32,pA,32,pA,NONE,pI,NONE,pE,NONE,pO,NONE,pN,3,pU,15,pA,15,pE
};

static int kana(uint8_t k) {
    uint8_t c = KANA[k * 2], v = KANA[k * 2 + 1];
    uint8_t s = nextIs();
    if (s >= KANA0) {
        s = (uint8_t)(s - KANA0);
        if (s < 10 && !(s & 1)) {
            if ((c == 8 && v == pU) || (c == NONE && v == pU) || ((c == 29 || c == 6) && v == pE) ||
                ((c == 28 || c == 5 || c == 14) && v == pI)) {
                if (c == NONE) c = 32;
                v = KANA[s * 2 + 1];
                skipChar();
            }
        } else if ((s == 0x42 || s == 0x44 || s == 0x46) && v == pI) {
            static const uint8_t yo[] = {15,16,9,10,28,28,14,14,5,5,19,20,11,12,17,18,25,26,3,4,22,23};
            uint8_t i;
            for (i = 0; i < sizeof yo; i += 2)
                if (yo[i] == c) { c = yo[i + 1]; v = KANA[s * 2 + 1]; skipChar(); break; }
        }
    }
    return addMora(c, v);
}

static int parse_text(const char *text) {
    g_src = (const uint8_t *)text;
    nph = mora = topMora = phrase0 = 0;
    groupOpen = 0;
    lastVowel = NONE;
    for (;;) {
        uint8_t c = nextIs();
        if (!c) break;
        skipChar();
        int ok = 1;
        if (c >= KANA0) ok = kana((uint8_t)(c - KANA0));
        else switch (c) {
            case ' ': case '|': case '/': case '\t': endPhrase(); break;
            case ',': case '.': case '!': case '\r': case '\n': endGroup(0); break;
            case '?': endGroup(1); break;
            case '^': ok = (mora && !topMora); topMora = mora; break;
            case '-': ok = (isVowel(lastVowel) && addMora(NONE, lastVowel)); break;
            default: ok = romaji(c);
        }
        if (!ok) return 0;
    }
    endGroup(0);
    return !nph || addPhone(pPAU, 2);
}

/* ==========================================================================
 * Synthesis -> ADPCM Buffer
 * ========================================================================== */
static int16_t g_prev_s12 = 0;

#ifdef __m68k__
static const int8_t ADPCM_DIFF2[8] = { -2, -2, -2, -2, 4, 8, 12, 16 };

/* Encode n pairs (2*n input samples) from ring -> n ADPCM bytes at 7.8125 kHz (all in registers!) */
static void adpcm_enc_7k_pairs_68k(int16_t *rp, uint8_t *dst, int n_pairs, int16_t *est_io, int8_t *sidx_io) {
    struct {
        int16_t *rp;
        uint8_t *dst;
        const int16_t *st;
        const int8_t  *df;
        int16_t est;
        int16_t sidx_b;
        int16_t cnt;
    } p;
    p.rp = rp; p.dst = dst; p.st = ADPCM_STEP; p.df = ADPCM_DIFF2;
    p.est = *est_io; p.sidx_b = (int16_t)((int16_t)(*sidx_io) << 1);
    p.cnt = (int16_t)(n_pairs - 1);
    __asm__ __volatile__ (
        "movea.l %0,%%a4\n\t"
        "movem.l %%d2-%%d7/%%a2-%%a3,-(%%sp)\n\t"
        "movea.l (%%a4),%%a0\n\t"
        "movea.l 4(%%a4),%%a1\n\t"
        "movea.l 8(%%a4),%%a2\n\t"
        "movea.l 12(%%a4),%%a3\n\t"
        "move.w  16(%%a4),%%d0\n\t" /* est */
        "move.w  18(%%a4),%%d1\n\t" /* sidx*2 */
        "move.w  20(%%a4),%%d7\n\t" /* cnt */
        "1:\n\t"
        /* --- Sample 0 -> low nibble in d6 --- */
        "move.w  (%%a0),%%d2\n\t"
        "clr.w   (%%a0)+\n\t"
        "cmp.w   #2047,%%d2\n\t"
        "ble.s   10f\n\t"
        "move.w  #2047,%%d2\n\t"
        "bra.s   11f\n\t"
        "10:\n\t"
        "cmp.w   #-2048,%%d2\n\t"
        "bge.s   11f\n\t"
        "move.w  #-2048,%%d2\n\t"
        "11:\n\t"
        "moveq   #0,%%d3\n\t"
        "sub.w   %%d0,%%d2\n\t"
        "bpl.s   12f\n\t"
        "moveq   #8,%%d3\n\t"
        "neg.w   %%d2\n\t"
        "12:\n\t"
        "move.w  0(%%a2,%%d1.w),%%d4\n\t"
        "move.w  %%d4,%%d5\n\t"
        "asr.w   #3,%%d5\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   13f\n\t"
        "or.w    #4,%%d3\n\t"
        "sub.w   %%d4,%%d2\n\t"
        "add.w   %%d4,%%d5\n\t"
        "13:\n\t"
        "asr.w   #1,%%d4\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   14f\n\t"
        "or.w    #2,%%d3\n\t"
        "sub.w   %%d4,%%d2\n\t"
        "add.w   %%d4,%%d5\n\t"
        "14:\n\t"
        "asr.w   #1,%%d4\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   15f\n\t"
        "or.w    #1,%%d3\n\t"
        "add.w   %%d4,%%d5\n\t"
        "15:\n\t"
        "btst    #3,%%d3\n\t"
        "beq.s   16f\n\t"
        "sub.w   %%d5,%%d0\n\t"
        "cmp.w   #-2048,%%d0\n\t"
        "bge.s   17f\n\t"
        "move.w  #-2048,%%d0\n\t"
        "bra.s   17f\n\t"
        "16:\n\t"
        "add.w   %%d5,%%d0\n\t"
        "cmp.w   #2047,%%d0\n\t"
        "ble.s   17f\n\t"
        "move.w  #2047,%%d0\n\t"
        "17:\n\t"
        "move.w  %%d3,%%d6\n\t" /* save lo nibble */
        "and.w   #7,%%d3\n\t"
        "move.b  0(%%a3,%%d3.w),%%d2\n\t"
        "ext.w   %%d2\n\t"
        "add.w   %%d2,%%d1\n\t"
        "bpl.s   18f\n\t"
        "moveq   #0,%%d1\n\t"
        "bra.s   19f\n\t"
        "18:\n\t"
        "cmp.w   #96,%%d1\n\t"
        "ble.s   19f\n\t"
        "moveq   #96,%%d1\n\t"
        "19:\n\t"
        /* --- Sample 1 -> high nibble in d3 --- */
        "move.w  (%%a0),%%d2\n\t"
        "clr.w   (%%a0)+\n\t"
        "cmp.w   #2047,%%d2\n\t"
        "ble.s   20f\n\t"
        "move.w  #2047,%%d2\n\t"
        "bra.s   21f\n\t"
        "20:\n\t"
        "cmp.w   #-2048,%%d2\n\t"
        "bge.s   21f\n\t"
        "move.w  #-2048,%%d2\n\t"
        "21:\n\t"
        "moveq   #0,%%d3\n\t"
        "sub.w   %%d0,%%d2\n\t"
        "bpl.s   22f\n\t"
        "moveq   #8,%%d3\n\t"
        "neg.w   %%d2\n\t"
        "22:\n\t"
        "move.w  0(%%a2,%%d1.w),%%d4\n\t"
        "move.w  %%d4,%%d5\n\t"
        "asr.w   #3,%%d5\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   23f\n\t"
        "or.w    #4,%%d3\n\t"
        "sub.w   %%d4,%%d2\n\t"
        "add.w   %%d4,%%d5\n\t"
        "23:\n\t"
        "asr.w   #1,%%d4\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   24f\n\t"
        "or.w    #2,%%d3\n\t"
        "sub.w   %%d4,%%d2\n\t"
        "add.w   %%d4,%%d5\n\t"
        "24:\n\t"
        "asr.w   #1,%%d4\n\t"
        "cmp.w   %%d4,%%d2\n\t"
        "blt.s   25f\n\t"
        "or.w    #1,%%d3\n\t"
        "add.w   %%d4,%%d5\n\t"
        "25:\n\t"
        "btst    #3,%%d3\n\t"
        "beq.s   26f\n\t"
        "sub.w   %%d5,%%d0\n\t"
        "cmp.w   #-2048,%%d0\n\t"
        "bge.s   27f\n\t"
        "move.w  #-2048,%%d0\n\t"
        "bra.s   27f\n\t"
        "26:\n\t"
        "add.w   %%d5,%%d0\n\t"
        "cmp.w   #2047,%%d0\n\t"
        "ble.s   27f\n\t"
        "move.w  #2047,%%d0\n\t"
        "27:\n\t"
        "move.w  %%d3,%%d2\n\t"
        "lsl.w   #4,%%d2\n\t"
        "or.w    %%d2,%%d6\n\t"
        "move.b  %%d6,(%%a1)+\n\t"
        "and.w   #7,%%d3\n\t"
        "move.b  0(%%a3,%%d3.w),%%d2\n\t"
        "ext.w   %%d2\n\t"
        "add.w   %%d2,%%d1\n\t"
        "bpl.s   28f\n\t"
        "moveq   #0,%%d1\n\t"
        "bra.s   29f\n\t"
        "28:\n\t"
        "cmp.w   #96,%%d1\n\t"
        "ble.s   29f\n\t"
        "moveq   #96,%%d1\n\t"
        "29:\n\t"
        "dbra    %%d7,1b\n\t"
        "move.w  %%d0,16(%%a4)\n\t"
        "move.w  %%d1,18(%%a4)\n\t"
        "movem.l (%%sp)+,%%d2-%%d7/%%a2-%%a3\n\t"
        :
        : "a" (&p)
        : "d0", "d1", "a0", "a1", "a4", "cc", "memory"
    );
    *est_io = p.est;
    *sidx_io = (int8_t)(p.sidx_b >> 1);
}
#endif

static void emit_ring_samples(uint8_t start_idx, int count, int upsample_2x) {
    int16_t est = g_adpcm.est;
    int8_t sidx = g_adpcm.step_idx;
    uint8_t nibble_hi = g_adpcm.nibble_hi;
    uint8_t cur_byte = g_adpcm.cur_byte;
    uint32_t out_bytes = g_adpcm.out_bytes;
    uint8_t *dst = g_adpcm.buf + out_bytes;
    const int16_t *step_tbl = ADPCM_STEP;
    const int8_t  *diff_tbl = ADPCM_DIFF;
    int16_t prev = g_prev_s12;
    int16_t *rp = ring + start_idx;
    int i;

    if (upsample_2x) {
        int max_n = (int)(ADPCM_BUF_SIZE - out_bytes);
        int n = count < max_n ? count : max_n;
        for (i = 0; i < n; i++) {
            int16_t v = *rp;
            *rp++ = 0;
            if (v > 2047) v = 2047; else if (v < -2048) v = -2048;
            int16_t mid = (int16_t)((prev + v) >> 1);
            prev = v;
            uint8_t c0, c1;
            ADPCM_ENCODE_NIBBLE12(mid, est, sidx, step_tbl, diff_tbl, c0);
            ADPCM_ENCODE_NIBBLE12(v,   est, sidx, step_tbl, diff_tbl, c1);
            *dst++ = (uint8_t)(c0 | (c1 << 4));
        }
        out_bytes += (uint32_t)n;
        for (; i < count; i++) *rp++ = 0;
    } else {
#ifdef __m68k__
        if (!nibble_hi && (count >= 2) && (out_bytes + (uint32_t)(count >> 1) <= ADPCM_BUF_SIZE)) {
            int np = count >> 1;
            adpcm_enc_7k_pairs_68k(rp, dst, np, &est, &sidx);
            rp += np << 1;
            dst += np;
            out_bytes += (uint32_t)np;
            count &= 1;
        }
#endif
        for (i = 0; i < count; i++) {
            int16_t v = *rp;
            *rp++ = 0;
            if (v > 2047) v = 2047; else if (v < -2048) v = -2048;
            if (out_bytes < ADPCM_BUF_SIZE) {
                uint8_t c;
                ADPCM_ENCODE_NIBBLE12(v, est, sidx, step_tbl, diff_tbl, c);
                if (!nibble_hi) {
                    cur_byte = c;
                    nibble_hi = 1;
                } else {
                    *dst++ = (uint8_t)(cur_byte | (c << 4));
                    out_bytes++;
                    nibble_hi = 0;
                }
            }
        }
    }
    g_prev_s12 = prev;
    g_adpcm.est = est;
    g_adpcm.step_idx = sidx;
    g_adpcm.nibble_hi = nibble_hi;
    g_adpcm.cur_byte = cur_byte;
    g_adpcm.out_bytes = out_bytes;
}

static int g_stream_underruns = 0;
static int g_stream_start_cs = 0;

/* Helper to render one frame from current acc[] into ring + optional DMA stream chunk */
typedef struct {
    uint16_t start;
    int frames;
    int upsample_2x;
    int stream_mode;
    int adpcm_mode;
#ifdef __m68k__
    struct iocs_chain2 chain[DMA_MAX_CHUNKS];
    int nchunks;
    int started;
    uint32_t chunk_off;
    int chunk_frames;
    int preroll_chunks;
    struct iocs_time ts0;
#endif
} RenderState;

static RenderState g_rs;

static void render_one_frame(int reuse_resp, int *last_v, int *last_u) {
    int v, u;
    if (!reuse_resp) {
        spectrum();
        maxLevel = 0;
        v = response(specV, respV, 1);
        u = response(specU, respU, 2);
        if (v) mirror_respV();
        if (u) mirror_respU();
        *last_v = v;
        *last_u = u;
    } else {
        v = *last_v;
        u = *last_u;
    }
    if (g_rs.frames > 0) {
        emit_ring_samples((uint8_t)(g_rs.start - 128), 128, g_rs.upsample_2x);
#ifdef __m68k__
        if (g_rs.stream_mode) {
            g_rs.chunk_frames++;
            if (g_rs.chunk_frames >= 8 && g_rs.nchunks < DMA_MAX_CHUNKS - 1) {
                uint32_t clen = g_adpcm.out_bytes - g_rs.chunk_off;
                if (clen > 0) {
                    int nc = g_rs.nchunks;
                    g_rs.chain[nc].addr = g_adpcm.buf + g_rs.chunk_off;
                    g_rs.chain[nc].len  = (unsigned short)clen;
                    g_rs.chain[nc].next = NULL;
                    if (nc > 0) g_rs.chain[nc - 1].next = &g_rs.chain[nc];
                    __asm__ __volatile__ ("" ::: "memory");
                    if (!g_rs.started) {
                        if (nc + 1 >= g_rs.preroll_chunks) {
                            struct iocs_time ts1 = _iocs_ontime();
                            g_stream_start_cs = ts1.sec - g_rs.ts0.sec;
                            if (g_stream_start_cs < 0) g_stream_start_cs += 8640000;
                            _iocs_adpcmlot(&g_rs.chain[0], g_rs.adpcm_mode);
                            g_rs.started = 1;
                        }
                    } else if (_iocs_adpcmsns() == 0) {
                        g_stream_underruns++;
                        _iocs_adpcmlot(&g_rs.chain[nc], g_rs.adpcm_mode);
                    }
                    g_rs.nchunks = nc + 1;
                    g_rs.chunk_off = g_adpcm.out_bytes;
                }
                g_rs.chunk_frames = 0;
            }
        }
#endif
    }
    overlapAdd((uint8_t)g_rs.start, v, u);
    g_rs.start = (uint16_t)(g_rs.start + 128);
    g_rs.frames++;
}

/* Auto-detect whether text needs awa-g2p (kanji, digits, mixed kana+ASCII, or English words) */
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
        if ((c >= 0x88 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) return 1; /* SJIS kanji */
        if (c == 0x82 && c1 >= 0x4F && c1 <= 0x9A) return 1;                /* SJIS full-width alnum */
        if ((c == 0x82 && c1 >= 0x9F && c1 <= 0xF1) || (c == 0x83 && c1 >= 0x40 && c1 <= 0x96)) has_kana = 1;
        s += 2;
    }
    if (has_kana && has_alpha) return 1;
    if (has_alpha && !has_accent && (has_upper || has_non_romaji)) return 1;
    return 0;
}

static int g_verbose_g2p = 0;

/* Print Koyori UTF-8 kana + '^' accent string as Shift-JIS on Human68k */
static void print_koyori_g2p_sjis(const char *s) {
    const uint8_t *p = (const uint8_t *)s;
    printf("G2P: ");
    while (*p) {
        if (*p < 0x80) {
            putchar(*p++);
        } else if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            uint16_t u = (uint16_t)(((uint16_t)(p[0] & 15) << 12) | ((uint16_t)(p[1] & 63) << 6) | (p[2] & 63));
            if (u >= 0x3041 && u <= 0x3093) {
                putchar(0x82);
                putchar((int)(0x9F + (u - 0x3041)));
            } else {
                putchar('?');
            }
            p += 3;
        } else {
            putchar(*p++);
        }
    }
    putchar('\n');
}

/* Convert awa-g2p Unicode codepoints into Koyori-compatible UTF-8 kana + '^' accent string */
static int g2p_to_koyori_utf8(const char *input, char *out, int max_out, int force_g2p) {
    static uint32_t cp[G2P_MAX_CP];
    int n = awa_g2p_convert_cp_ex(input, cp, G2P_MAX_CP, force_g2p);
    int i, pos = 0;
    int has_kana = 0, has_acc = 0, last_was_kana = 0;

    for (i = 0; i < n && pos < max_out - 4; i++) {
        uint32_t u = cp[i];
        if (u >= 0x30A1u && u <= 0x30F6u) u -= 0x60u; /* Katakana -> Hiragana */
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

static int synthesize_koyori_x68k(const char *text, int upsample_2x, int stream_mode, int adpcm_mode, int half_mode, int g2p_mode) {
    static char dic_sjis[1024];
    static char g2p_utf8[1024];
    init_weight_offsets();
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
    if (!parse_text(text)) {
        /* Fallback: if native Romaji/kana parser rejected text in auto mode, retry via awa-g2p */
        if (g2p_mode == 0 && !used_g2p) {
            g2p_to_koyori_utf8(text, g2p_utf8, (int)sizeof(g2p_utf8), 1);
            if (parse_text(g2p_utf8)) goto parsed_ok;
        }
        printf("Error: unsupported character or too many phonemes.\n");
        return -1;
    }
parsed_ok:
    if (!nph) return 0;

    memset(ring, 0, sizeof ring);
    adpcm_init(&g_adpcm);
    g_prev_s12 = 0;
    f0s = 0;
    pitchPhase = 0;
    rng = 0xACE1;
    g_stream_underruns = 0;
    g_stream_start_cs = 0;

    g_rs.start = 0;
    g_rs.frames = 0;
    g_rs.upsample_2x = upsample_2x;
    g_rs.stream_mode = stream_mode;
    g_rs.adpcm_mode = adpcm_mode;
#ifdef __m68k__
    g_rs.nchunks = 0;
    g_rs.started = 0;
    g_rs.chunk_off = 0;
    g_rs.chunk_frames = 0;
    g_rs.preroll_chunks = (upsample_2x && !half_mode) ? 3 : 2;
    g_rs.ts0 = _iocs_ontime();
    if (stream_mode) _iocs_adpcmmod(0);
#endif

    uint8_t idx = 0, hop = 1, dur = 0;
    int last_v = 0, last_u = 0;

    for (;;) {
        while (hop >= dur) {
            if (dur) {
                hop = (uint8_t)(hop - dur);
                if (++idx >= nph) goto done;
            }
            setPhone(idx);
            net(idx, 32);
            dur = DURT[(acc[0] >> 7) + 256];
        }
        if (!half_mode || (g_rs.frames & 1) == 0) {
            net(idx, (uint8_t)(((uint16_t)hop * 64 + 32) / dur));
            render_one_frame(0, &last_v, &last_u);
        } else {
            render_one_frame(1, &last_v, &last_u);
        }
        hop = (uint8_t)(hop + 3);
    }
done:
    if (g_rs.frames > 0) {
        emit_ring_samples((uint8_t)(g_rs.start - 128), 128, upsample_2x);
        emit_ring_samples((uint8_t)g_rs.start, 57, upsample_2x);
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
    return g_rs.frames;
}

#include "koyori_zero.h"
#include "zero_kvid.h"
#include "zero_sing.h"

/* Default SJIS phrases: "こんにちわ、こより ぜ^ろです。" / "こんにちわ、こより ぴ^こです。" */
static const uint8_t DEFAULT_ZERO_SJIS[] = {
    0x82,0xB1, 0x82,0xF1, 0x82,0xC9, 0x82,0xBF, 0x82,0xED, 0x81,0x41,
    0x82,0xB1, 0x82,0xE6, 0x82,0xE8, 0x20, 0x82,0xBA, 0x5E, 0x82,0xEB,
    0x82,0xC5, 0x82,0xB7, 0x81,0x42, 0x00
};
static const uint8_t DEFAULT_PICO_SJIS[] = {
    0x82,0xB1, 0x82,0xF1, 0x82,0xC9, 0x82,0xBF, 0x82,0xED, 0x81,0x41,
    0x82,0xB1, 0x82,0xE6, 0x82,0xE8, 0x20, 0x82,0xD2, 0x5E, 0x82,0xB1,
    0x82,0xC5, 0x82,0xB7, 0x81,0x42, 0x00
};

static void print_help(void) {
    printf("Koyori-TTS Zero/Pico for X68000 v1.15.3 (Zero 0-NN / YM2151 FM+Sing / Pico 996B NN + DIC.DAT + DMA)\n");
    printf("Usage: koyori68k.x [options] [text]\n");
    printf("Options:\n");
    printf("  -zero     Use Koyori-TTS Zero engine (default, 0-NN, real-time on 10MHz -7k!)\n");
    printf("  -fm       Pure YM2151 (OPM) FM voice mode (-opm alias, zero ADPCM!)\n");
    printf("  -sing [sakura|chocho|<score>]  Real-time YM2151 FM singing (+Ch6 accomp!)\n");
    printf("  -singfile <path>               Sing from a score text file (-sf alias, up to 16KB)\n");
    printf("  -bgm <path>                    Play raw OKI ADPCM backing track during -sing!\n");
    printf("  -nobgm                         Disable score-file 'bgm' & 'delay' (use Ch 6 FM)\n");
    printf("  -video <path>                  Play KVID 16/256-col GVRAM video (-vid alias)\n");
    printf("  -novideo                       Disable score-file 'video' directive (-novid)\n");
    printf("  -laglog <path>                 Save KVID real-time lag profile to file (-prof)\n");
    printf("  -delay <cs>                    Initial wait in 10ms ticks for -bgm sync (-wait)\n");
    printf("  -ch6 / -noch6                  Force YM2151 Ch 6 accompaniment ON / OFF\n");
    printf("  -male                          Male voice preset for -fm / -sing (formant 80%%)\n");
    printf("  -formant <pct>                 Formant scale 50..150 for -fm/-sing (-fmt alias)\n");
    printf("  -speed <pct>                   Speech speed 50..400%% for Zero/-fm (-spd alias, 400=4x)\n");
    printf("  -transpose <n>                 Transpose singing by n semitones (-tr alias)\n");
    printf("  -pico     Use Koyori-TTS Pico engine (996B NN, full 16ms; -full alias)\n");
    printf("  -half     Use Koyori-TTS Pico in 32ms half-rate mode (real-time on XVI 16MHz)\n");
    printf("  -stream   Real-time streaming playback via Linked-Chain ADPCM DMA\n");
    printf("  -15k      Output 15.625 kHz ADPCM (default)\n");
    printf("  -7k       Output 7.8125 kHz ADPCM (native 8kHz in Zero, real-time on 10MHz!)\n");
    printf("  -g2p      Enable awa-g2p + DIC.DAT (default for all text input)\n");
    printf("  -raw      Disable awa-g2p (direct kana + '^' accent or Romaji)\n");
    printf("  -dicfile <path>  Specify external dictionary file (default: DIC.DAT)\n");
    printf("  -o <path> Save raw OKI ADPCM output to file\n");
    printf("  -silent   Skip ADPCM playback (-silence, -noplay alias)\n");
    printf("  -v        Print G2P reading (kana + '^' accent) before synthesis\n");
    printf("  -help     Show this help message\n");
    printf("Examples:\n");
    printf("  koyori68k.x -7k -stream <SJIS kanji/English text>\n");
    printf("  koyori68k.x -stream <SJIS text>          (16MHz+ full 15.625kHz)\n");
    printf("  koyori68k.x -pico -stream <SJIS text>    (25MHz+ Pico 996B NN)\n");
    printf("  koyori68k.x -raw \"konnichiw'a\"           (direct Romaji/kana '^')\n");
}

int main(int argc, char **argv) {
    const char *text = NULL;
    int upsample_2x = 1;
    int sr = 15625;
    int adpcm_mode = 0x0403;
    int stream_mode = 0;
    int half_mode = 0;
    int zero_mode = 1; /* Default: Koyori-TTS Zero */
    const char *dic_path = "DIC.DAT";
    int g2p_mode = 1;  /* Default: awa-g2p enabled unless -raw */
    int g2p_explicit = 0;
    const char *out_path = NULL;
    int silent_mode = 0;
    int sing_mode = 0;
    const char *sing_arg = NULL;
    const char *sing_file = NULL;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-help") == 0 || strcmp(argv[i], "-h") == 0 ||
            strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-?") == 0) {
            print_help();
            return 0;
        } else if (strcmp(argv[i], "-zero") == 0 || strcmp(argv[i], "-z") == 0) {
            zero_mode = 1;
        } else if (strcmp(argv[i], "-fm") == 0 || strcmp(argv[i], "-opm") == 0) {
            zero_mode = 1;
            z_fm_mode = 1;
        } else if (strcmp(argv[i], "-sing") == 0) {
            sing_mode = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') sing_arg = argv[++i];
        } else if ((strcmp(argv[i], "-singfile") == 0 || strcmp(argv[i], "-sf") == 0) && i + 1 < argc) {
            sing_mode = 1;
            sing_file = argv[++i];
        } else if (strcmp(argv[i], "-bgm") == 0 && i + 1 < argc) {
            z_sing_bgm_path = argv[++i];
            z_sing_bgm_disabled = 0;
        } else if (strcmp(argv[i], "-nobgm") == 0) {
            z_sing_bgm_disabled = 1;
        } else if ((strcmp(argv[i], "-delay") == 0 || strcmp(argv[i], "-wait") == 0) && i + 1 < argc) {
            const char *ds = argv[++i];
            int val = 0;
            while (*ds >= '0' && *ds <= '9') { val = val * 10 + (*ds - '0'); ds++; }
            z_sing_cli_delay_cs = val;
        } else if (strcmp(argv[i], "-ch6") == 0 || strcmp(argv[i], "-accomp") == 0) {
            z_sing_ch6_mode = 1;
        } else if (strcmp(argv[i], "-noch6") == 0 || strcmp(argv[i], "-noaccomp") == 0) {
            z_sing_ch6_mode = -1;
        } else if (strcmp(argv[i], "-male") == 0) {
            z_fm_formant_pct = 80;
            z_fm_pitch_pct = 55;
        } else if ((strcmp(argv[i], "-formant") == 0 || strcmp(argv[i], "-fmt") == 0) && i + 1 < argc) {
            const char *fs = argv[++i];
            int val = 0;
            while (*fs >= '0' && *fs <= '9') { val = val * 10 + (*fs - '0'); fs++; }
            if (val >= 50 && val <= 150) z_fm_formant_pct = val;
        } else if ((strcmp(argv[i], "-speed") == 0 || strcmp(argv[i], "-spd") == 0) && i + 1 < argc) {
            const char *ss = argv[++i];
            int val = 0;
            while (*ss >= '0' && *ss <= '9') { val = val * 10 + (*ss - '0'); ss++; }
            if (val >= 50 && val <= 400) z_speed_pct = val;
        } else if ((strcmp(argv[i], "-video") == 0 || strcmp(argv[i], "-vid") == 0) && i + 1 < argc) {
            z_kvid_path = argv[++i];
            z_kvid_disabled = 0;
        } else if (strcmp(argv[i], "-novideo") == 0 || strcmp(argv[i], "-novid") == 0) {
            z_kvid_disabled = 1;
        } else if ((strcmp(argv[i], "-laglog") == 0 || strcmp(argv[i], "-prof") == 0) && i + 1 < argc) {
            z_kvid_laglog_path = argv[++i];
        } else if ((strcmp(argv[i], "-transpose") == 0 || strcmp(argv[i], "-tr") == 0) && i + 1 < argc) {
            const char *ts = argv[++i];
            int sgn = 1, val = 0;
            if (*ts == '-') { sgn = -1; ts++; }
            else if (*ts == '+') { ts++; }
            while (*ts >= '0' && *ts <= '9') { val = val * 10 + (*ts - '0'); ts++; }
            z_sing_cli_transpose = sgn * val;
        } else if (strcmp(argv[i], "-pico") == 0 || strcmp(argv[i], "-full") == 0) {
            zero_mode = 0;
            half_mode = 0;
            z_fm_mode = 0;
        } else if (strcmp(argv[i], "-7k") == 0 || strcmp(argv[i], "-8k") == 0) {
            upsample_2x = 0;
            sr = 7812;
            adpcm_mode = 0x0203;
        } else if (strcmp(argv[i], "-15k") == 0 || strcmp(argv[i], "-16k") == 0) {
            upsample_2x = 1;
            sr = 15625;
            adpcm_mode = 0x0403;
        } else if (strcmp(argv[i], "-stream") == 0 || strcmp(argv[i], "-rt") == 0) {
            stream_mode = 1;
        } else if (strcmp(argv[i], "-half") == 0 || strcmp(argv[i], "-fast") == 0) {
            zero_mode = 0;
            half_mode = 1;
        } else if (strcmp(argv[i], "-g2p") == 0 || strcmp(argv[i], "-awa") == 0) {
            g2p_mode = 1;
            g2p_explicit = 1;
        } else if (strcmp(argv[i], "-raw") == 0 || strcmp(argv[i], "-nog2p") == 0) {
            g2p_mode = -1;
            g2p_explicit = 1;
        } else if ((strcmp(argv[i], "-dicfile") == 0 || strcmp(argv[i], "-df") == 0) && i + 1 < argc) {
            dic_path = argv[++i];
        } else if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "-out") == 0) && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "-silent") == 0 || strcmp(argv[i], "-silence") == 0 || strcmp(argv[i], "-noplay") == 0) {
            silent_mode = 1;
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "-verbose") == 0 || strcmp(argv[i], "-show-g2p") == 0) {
            g_verbose_g2p = 1;
        } else {
            text = argv[i];
        }
    }
    if (silent_mode || z_fm_mode) stream_mode = 0;

    if (!text) {
        text = (const char *)(zero_mode ? DEFAULT_ZERO_SJIS : DEFAULT_PICO_SJIS);
        if (!g2p_explicit) g2p_mode = -1; /* preserve built-in '^' accent demo */
    }

    if (!sing_mode && z_kvid_path && !z_kvid_disabled) {
        return kvid_play_standalone(z_kvid_path);
    }

    if (sing_mode) {
        if (!(g2p_explicit && g2p_mode < 0)) dic_load(dic_path);
        z_sing_bgm_adpcm_mode = adpcm_mode;
        if (z_kvid_path && !z_kvid_disabled) kvid_open(z_kvid_path);
        if (!g_kvid.active) {
            printf("Koyori-TTS Zero for X68000 v1.15.3 (YM2151 OPM Real-Time Singing%s)\n",
                   z_sing_bgm_path ? " + ADPCM BGM" : "");
        }
#ifdef __m68k__
        struct iocs_time t0 = _iocs_ontime();
        int notes = sing_file ? synthesize_koyori_sing_file_x68k(sing_file)
                              : synthesize_koyori_sing_x68k(sing_arg);
        struct iocs_time t1 = _iocs_ontime();
        int had_kvid = g_kvid.active;
        if (had_kvid) kvid_close();
        if (notes < 0) return 1;
        if (had_kvid) {
            printf("Koyori-TTS Zero for X68000 v1.15.3 (YM2151 OPM Real-Time Singing%s + KVID)\n",
                   z_sing_bgm_path ? " + ADPCM BGM" : "");
        }
        int elapsed_cs = t1.sec - t0.sec;
        if (elapsed_cs < 0) elapsed_cs += 8640000;
        printf("Sang %d notes (%d.%02ds real-time via YM2151 OPM, 0 ADPCM)\n",
               notes, elapsed_cs / 100, elapsed_cs % 100);
        if (g_kvid.frames_drawn > 0) {
            printf("KVID: %lu frames (Read %lu.%02lus, Decode+GVRAM %lu.%02lus, %lu ms/f)\n",
                   (unsigned long)g_kvid.frames_drawn,
                   (unsigned long)(g_kvid.read_cs_total / 100), (unsigned long)(g_kvid.read_cs_total % 100),
                   (unsigned long)(g_kvid.decode_cs_total / 100), (unsigned long)(g_kvid.decode_cs_total % 100),
                   (unsigned long)((g_kvid.decode_cs_total * 10) / g_kvid.frames_drawn));
            kvid_print_lag_report();
        }
        printf("Finished.\n");
#else
        if (sing_file) synthesize_koyori_sing_file_x68k(sing_file);
        else           synthesize_koyori_sing_x68k(sing_arg);
        if (g_kvid.active) kvid_close();
#endif
        return 0;
    }

    int use_g2p = (g2p_mode > 0) || (g2p_mode == 0 && should_use_awa_g2p(text));
    if (use_g2p) dic_load(dic_path);
    if (z_fm_mode) {
        printf("Koyori-TTS Zero for X68000 v1.15.3 (YM2151 OPM FM%s)\n",
               use_g2p ? (g_dic.loaded ? ", awa-g2p+DIC" : ", awa-g2p") : "");
    } else {
        printf("Koyori-TTS %s for X68000 v1.15.3 (%d Hz ADPCM%s%s%s)\n",
               zero_mode ? "Zero" : "Pico",
               sr, use_g2p ? (g_dic.loaded ? ", awa-g2p+DIC" : ", awa-g2p") : "",
               (!zero_mode && half_mode) ? ", 32ms-half" : "",
               stream_mode ? ", DMA stream" : "");
    }
    init_weight_offsets();
#ifdef __m68k__
    struct iocs_time t0 = _iocs_ontime();
    int frames = zero_mode
        ? synthesize_koyori_zero_x68k(text, upsample_2x, stream_mode, adpcm_mode, g2p_mode)
        : synthesize_koyori_x68k(text, upsample_2x, stream_mode, adpcm_mode, half_mode, g2p_mode);
    struct iocs_time t1 = _iocs_ontime();
    if (frames <= 0) return 1;
    int elapsed_cs = t1.sec - t0.sec;
    if (elapsed_cs < 0) elapsed_cs += 8640000;
    int audio_cs = (int)(((int32_t)frames * 160L) / 100L); /* 16ms/frame */
    if (z_fm_mode) {
        printf("Played %d FM frames (%d.%02ds real-time via YM2151 OPM)\n",
               z_fm_frames, elapsed_cs / 100, elapsed_cs % 100);
    } else if (stream_mode) {
        printf("Streamed %d frames (%d.%02ds audio, %lu ADPCM bytes)\n",
               frames, audio_cs / 100, audio_cs % 100, (unsigned long)g_adpcm.out_bytes);
        printf("Start latency: %d.%02ds, Total: %d.%02ds, Underruns: %d\n",
               g_stream_start_cs / 100, g_stream_start_cs % 100,
               elapsed_cs / 100, elapsed_cs % 100, g_stream_underruns);
    } else {
        int rtf_x100 = (audio_cs > 0) ? (int)(((int32_t)elapsed_cs * 100L) / audio_cs) : 0;
        printf("Synthesized %d frames (%d.%02ds audio, %lu ADPCM bytes)\n",
               frames, audio_cs / 100, audio_cs % 100, (unsigned long)g_adpcm.out_bytes);
        printf("Synthesis time: %d.%02d sec (RTF %d.%02dx)\n",
               elapsed_cs / 100, elapsed_cs % 100, rtf_x100 / 100, rtf_x100 % 100);
    }
    if (out_path) {
        FILE *fp = fopen(out_path, "wb");
        if (fp) {
            fwrite(g_adpcm.buf, 1, g_adpcm.out_bytes, fp);
            fclose(fp);
            printf("Saved %lu ADPCM bytes to %s\n", (unsigned long)g_adpcm.out_bytes, out_path);
        } else {
            printf("Error: failed to open %s\n", out_path);
        }
    }
    if (!stream_mode && !silent_mode && !z_fm_mode) {
        printf("Playing ADPCM (%d Hz)...\n", sr);
        _iocs_adpcmmod(0);
        _iocs_adpcmout(g_adpcm.buf, adpcm_mode, (int)g_adpcm.out_bytes);
        while (_iocs_adpcmsns() != 0) {}
    }
    printf("Finished.\n");
#else
    int frames = zero_mode
        ? synthesize_koyori_zero_x68k(text, upsample_2x, stream_mode, adpcm_mode, g2p_mode)
        : synthesize_koyori_x68k(text, upsample_2x, stream_mode, adpcm_mode, half_mode, g2p_mode);
    if (frames <= 0) return 1;
    printf("Synthesized %d frames (%lu ADPCM bytes)\n", frames, (unsigned long)g_adpcm.out_bytes);
    const char *save_p = out_path ? out_path : "out_koyori_x68k.pcm";
    FILE *fp = fopen(save_p, "wb");
    if (fp) {
        fwrite(g_adpcm.buf, 1, g_adpcm.out_bytes, fp);
        fclose(fp);
    }
#endif
    return 0;
}
