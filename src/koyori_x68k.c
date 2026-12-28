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

#define KOYORI_MAX_PHONES 254
#define ADPCM_BUF_SIZE    131072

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

static void adpcm_push_sample(AdpcmEnc *e, int16_t s) {
    if (e->out_bytes >= ADPCM_BUF_SIZE) return;
    int16_t diff = (s >> 4) - e->est;
    uint8_t code = 0;
    if (diff < 0) { code = 8; diff = -diff; }
    int16_t step = ADPCM_STEP[e->step_idx];
    int16_t delta = step >> 3;
    if (diff >= step) { code |= 4; diff -= step; delta += step; }
    step >>= 1;
    if (diff >= step) { code |= 2; diff -= step; delta += step; }
    step >>= 1;
    if (diff >= step) { code |= 1; delta += step; }
    if (code & 8) e->est -= delta; else e->est += delta;
    if (e->est > 2047) e->est = 2047;
    else if (e->est < -2048) e->est = -2048;
    e->step_idx += ADPCM_DIFF[code & 7];
    if (e->step_idx < 0) e->step_idx = 0;
    else if (e->step_idx > 48) e->step_idx = 48;
    if (!e->nibble_hi) {
        e->cur_byte = code & 0x0F;
        e->nibble_hi = 1;
    } else {
        e->buf[e->out_bytes++] = (uint8_t)(e->cur_byte | ((code & 0x0F) << 4));
        e->nibble_hi = 0;
    }
}

static void adpcm_flush(AdpcmEnc *e) {
    if (e->nibble_hi && e->out_bytes < ADPCM_BUF_SIZE) {
        e->buf[e->out_bytes++] = e->cur_byte;
        e->nibble_hi = 0;
    }
}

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

/* a[0..n-1] += (int16_t)(w[0..n-1] * x) (16-bit wrapping, exact match to AVR/Z80) */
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
static inline uint8_t phoneAt(uint8_t i) { return i < nph ? ph[i] : (uint8_t)pPAU; }

static void net(uint8_t i, uint8_t pos) {
    const uint8_t rev = (uint8_t)(63 - pos);
    const int8_t *el = embed(phoneAt((uint8_t)(i - 1)));
    const int8_t *em = embed(ph[i]);
    const int8_t *er = embed(phoneAt((uint8_t)(i + 1)));
    int16_t u[16];
    uint8_t j, pass;

    memcpy(acc, sacc, sizeof sacc);
    int16_t kl = TKL[pos], kr = TKL[rev];
    const int8_t *w = WW;
    for (j = 0; j < 6; j++, w += 16) macCol(acc, w, (int16_t)((int16_t)(kl * (int16_t)el[j]) >> 4), 16);
    for (j = 0; j < 6; j++, w += 16) macCol(acc, w, (int16_t)((int16_t)(kr * (int16_t)er[j]) >> 4), 16);
    macCol(acc, el, TAL[pos], 16);
    macCol(acc, er, TAL[rev], 16);
    macCol(acc, em, TA0[pos], 16);
    const int16_t phase = (int16_t)(2 * (int16_t)pos - 63);
    macCol(acc, w, (int16_t)(phase * 2), 16);
    macCol(acc, w + 16, TL[pos], 16);
    macCol(acc, w + 32, TL[rev], 16);
    for (j = 0; j < 16; j++) u[j] = tanhLookup(TANH1, acc[j]);
    for (pass = 0; pass < 4; pass++) {
        load16(acc, CC, 16);
        w = WR;
        for (j = 0; j < 16; j++, w += 16) macCol(acc, w, u[j], 16);
        for (j = 0; j < 16; j++) u[j] = (int16_t)(u[j] + tanhLookup(TANH2, acc[j]));
    }
    load16(acc, CZ, 24);
    w = WO;
    for (j = 0; j < 16; j++, w += 24) macCol(acc, w, u[j], 24);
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

static inline void addPulse(uint8_t at, const int16_t *r, int half) {
    uint8_t i;
    if (!half) {
        const int16_t *p = r + 56;
        for (i = 28; i; i--, p -= 2) ring[at++] += *p;
        for (i = 29; i; i--, p += 2) ring[at++] += *p;
    } else {
        at++;
        const int16_t *p = r + 55;
        for (i = 28; i; i--, p -= 2) ring[at++] += *p;
        p = r + 1;
        for (i = 28; i; i--, p += 2) ring[at++] += *p;
    }
}

static void addNoise(uint8_t at, int neg) {
    const int16_t *p = respU + 28;
    int8_t d = -1;
    uint8_t i;
    for (i = 57; i; i--) {
        if (neg) ring[at] = (int16_t)(ring[at] - *p);
        else     ring[at] = (int16_t)(ring[at] + *p);
        at++;
        if (p == respU) d = 1;
        p += d;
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
        addPulse((uint8_t)(base + (uint8_t)(q >> 8)), respV, (q & 0x80) != 0);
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
static int16_t g_prev_pcm = 0;

static void emit_ring_samples(uint8_t start_idx, int count, int upsample_2x) {
    int i;
    for (i = 0; i < count; i++) {
        uint8_t pos = (uint8_t)(start_idx + i);
        int32_t v = ring[pos];
        ring[pos] = 0;
        /* ring[] has 4 fractional bits (~[-2000..+2000]); << 4 maps cleanly to 16-bit PCM */
        int16_t s = sat16(v << 4);
        if (upsample_2x) {
            int16_t mid = (int16_t)(((int32_t)g_prev_pcm + (int32_t)s) >> 1);
            adpcm_push_sample(&g_adpcm, mid);
            adpcm_push_sample(&g_adpcm, s);
            g_prev_pcm = s;
        } else {
            adpcm_push_sample(&g_adpcm, s);
        }
    }
}

static int synthesize_koyori_x68k(const char *text, int upsample_2x) {
    if (!parse_text(text)) {
        printf("Error: unsupported character or too many phonemes.\n");
        return -1;
    }
    if (!nph) return 0;

    memset(ring, 0, sizeof ring);
    adpcm_init(&g_adpcm);
    g_prev_pcm = 0;
    f0s = 0;
    pitchPhase = 0;
    rng = 0xACE1;

    uint16_t start = 0;
    uint8_t idx = 0, hop = 1, dur = 0;
    int frames = 0;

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
        net(idx, (uint8_t)(((uint16_t)hop * 64 + 32) / dur));
        spectrum();
        maxLevel = 0;
        int v = response(specV, respV, 1);
        int u = response(specU, respU, 2);
        /* Drain the previous 128-sample half once its overlap tail (57 samples) is complete */
        if (frames > 0) {
            emit_ring_samples((uint8_t)(start - 128), 128, upsample_2x);
        }
        overlapAdd((uint8_t)start, v, u);
        start = (uint16_t)(start + 128);
        hop = (uint8_t)(hop + 3);
        frames++;
    }
done:
    if (frames > 0) {
        emit_ring_samples((uint8_t)(start - 128), 128, upsample_2x);
        emit_ring_samples((uint8_t)start, 57, upsample_2x);
    }
    adpcm_flush(&g_adpcm);
    return frames;
}

/* Default SJIS phrase: "こんにちわ、こより ぴ^こです。" */
static const uint8_t DEFAULT_SJIS[] = {
    0x82,0xB1, 0x82,0xF1, 0x82,0xC9, 0x82,0xBF, 0x82,0xED, 0x81,0x41,
    0x82,0xB1, 0x82,0xE6, 0x82,0xE8, 0x20, 0x82,0xD2, 0x5E, 0x82,0xB1,
    0x82,0xC5, 0x82,0xB7, 0x81,0x42, 0x00
};

static void print_help(void) {
    printf("Koyori-TTS Pico for X68000 v1.0.0 (996B neural TTS, MC68000 ASM)\n");
    printf("Usage: koyori68k.x [options] [kana/romaji text]\n");
    printf("Options:\n");
    printf("  -15k      Output 15.625 kHz ADPCM (2x midpoint-interpolated, default)\n");
    printf("  -7k       Output 7.8125 kHz ADPCM (native 1:1, half buffer)\n");
    printf("  -help     Show this help message\n");
    printf("Notes:\n");
    printf("  Accepts Shift-JIS hiragana/katakana, UTF-8 kana, or Romaji.\n");
    printf("  Use '^' for accent nucleus and space for accent phrase boundary.\n");
    printf("Examples:\n");
    printf("  koyori68k.x\n");
    printf("  koyori68k.x \"konnichiwa, koyori pi^ko desu.\"\n");
    printf("  koyori68k.x -7k \"ohayou gozaimasu.\"\n");
}

int main(int argc, char **argv) {
    const char *text = (const char *)DEFAULT_SJIS;
    int upsample_2x = 1;
    int sr = 15625;
    int adpcm_mode = 0x0403;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-help") == 0 || strcmp(argv[i], "-h") == 0 ||
            strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-?") == 0) {
            print_help();
            return 0;
        } else if (strcmp(argv[i], "-7k") == 0 || strcmp(argv[i], "-8k") == 0) {
            upsample_2x = 0;
            sr = 7812;
            adpcm_mode = 0x0203;
        } else if (strcmp(argv[i], "-15k") == 0 || strcmp(argv[i], "-16k") == 0) {
            upsample_2x = 1;
            sr = 15625;
            adpcm_mode = 0x0403;
        } else {
            text = argv[i];
        }
    }

    printf("Koyori-TTS Pico for X68000 v1.0.0 (%d Hz ADPCM)\n", sr);
#ifdef __m68k__
    struct iocs_time t0 = _iocs_ontime();
    int frames = synthesize_koyori_x68k(text, upsample_2x);
    struct iocs_time t1 = _iocs_ontime();
    if (frames <= 0) return 1;
    int elapsed_cs = t1.sec - t0.sec;
    if (elapsed_cs < 0) elapsed_cs += 8640000;
    int audio_cs = (int)(((int32_t)frames * 160L) / 100L); /* 16ms/frame */
    int rtf_x100 = (audio_cs > 0) ? (int)(((int32_t)elapsed_cs * 100L) / audio_cs) : 0;
    printf("Synthesized %d frames (%d.%02ds audio, %lu ADPCM bytes)\n",
           frames, audio_cs / 100, audio_cs % 100, (unsigned long)g_adpcm.out_bytes);
    printf("Synthesis time: %d.%02d sec (RTF %d.%02dx)\n",
           elapsed_cs / 100, elapsed_cs % 100, rtf_x100 / 100, rtf_x100 % 100);
    printf("Playing ADPCM (%d Hz)...\n", sr);
    _iocs_adpcmmod(0);
    _iocs_adpcmout(g_adpcm.buf, adpcm_mode, (int)g_adpcm.out_bytes);
    while (_iocs_adpcmsns() != 0) {}
    printf("Finished.\n");
#else
    (void)adpcm_mode;
    int frames = synthesize_koyori_x68k(text, upsample_2x);
    if (frames <= 0) return 1;
    printf("Synthesized %d frames (%lu ADPCM bytes)\n", frames, (unsigned long)g_adpcm.out_bytes);
    FILE *fp = fopen("out_koyori_x68k.pcm", "wb");
    if (fp) {
        fwrite(g_adpcm.buf, 1, g_adpcm.out_bytes, fp);
        fclose(fp);
    }
#endif
    return 0;
}
