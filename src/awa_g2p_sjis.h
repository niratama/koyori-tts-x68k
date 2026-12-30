/*
 * awa_g2p_sjis.h - Pure-C, zero-malloc, Shift-JIS/UTF-8 native port of awa-g2p
 * Uses pre-decoded static tables from awa_g2p_data.h (1,200 kanji + accent rules + numbers + ASCII).
 */
#ifndef AWA_G2P_SJIS_H
#define AWA_G2P_SJIS_H

#include <stdint.h>
#include <string.h>
#include "awa_g2p_data.h"

#ifndef G2P_MAX_CP
#define G2P_MAX_CP 512
#endif

static int g2p_is_kanji(uint32_t c) { return (c >= 0x4E00u && c <= 0x9FFFu) || c == 0x3005u; }
static int g2p_is_hira(uint32_t c)  { return c >= 0x3041u && c <= 0x3096u; }
static int g2p_is_kata(uint32_t c)  { return (c >= 0x30A1u && c <= 0x30FAu) || c == 0x30FCu; }
static int g2p_is_alpha(uint32_t c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
static char g2p_tolower(uint32_t c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : (char)c; }
static int g2p_is_vowel(char c) { return c=='a'||c=='e'||c=='i'||c=='o'||c=='u'||c=='y'; }
static int g2p_vidx(char c) {
    if (c == 'a') return 0;
    if (c == 'i') return 1;
    if (c == 'u') return 2;
    if (c == 'e') return 3;
    if (c == 'o') return 4;
    return -1;
}
static uint32_t g2p_kana_id_to_cp(uint8_t id) { return (id == 91) ? 0x30FCu : (0x30A0u + (uint32_t)id); }

static int g2p_bsearch_u16(const uint16_t *a, int n, uint16_t key) {
    int l = 0, r = n - 1;
    while (l <= r) {
        int m = (l + r) >> 1;
        if (a[m] == key) return m;
        if (a[m] < key) l = m + 1;
        else r = m - 1;
    }
    return -1;
}

static uint16_t g2p_ctx_hash16(int tag, uint32_t cp_p, uint32_t cp_c, uint32_t cp_n) {
    uint64_t h = (uint64_t)tag * 0x9E3779B97F4A7C15ULL
               + (uint64_t)(cp_p + 1) * 0xBF58476D1CE4E5B9ULL
               + (uint64_t)(cp_c + 1) * 0x94D049BB133111EBULL
               + (uint64_t)(cp_n + 1) * 0x517CC1B727220A95ULL;
    h ^= h >> 30; h *= 0xBF58476D1CE4E5B9ULL;
    h ^= h >> 27; h *= 0x94D049BB133111EBULL;
    h ^= h >> 31;
    return (uint16_t)(h & 0xFFFFu);
}

static void g2p_push_cp(uint32_t *out, int *n, int max_n, uint32_t c) {
    if (*n < max_n) out[(*n)++] = c;
}

static void g2p_push_u16_str(uint32_t *out, int *n, int max_n, const uint16_t *s) {
    while (*s && *n < max_n) out[(*n)++] = *s++;
}

static int g2p_emit_cv(char c, int v, uint32_t *out, int *n, int max_n) {
    static const uint16_t ROWS[12][5] = {
        {0x30AB,0x30AD,0x30AF,0x30B1,0x30B3}, {0x30AC,0x30AE,0x30B0,0x30B2,0x30B4},
        {0x30B5,0x30B7,0x30B9,0x30BB,0x30BD}, {0x30B6,0x30B8,0x30BA,0x30BC,0x30BE},
        {0x30BF,0x30C1,0x30C4,0x30C6,0x30C8}, {0x30C0,0x30C2,0x30C5,0x30C7,0x30C9},
        {0x30CA,0x30CB,0x30CC,0x30CD,0x30CE}, {0x30CF,0x30D2,0x30D5,0x30D8,0x30DB},
        {0x30D0,0x30D3,0x30D6,0x30D9,0x30DC}, {0x30D1,0x30D4,0x30D7,0x30DA,0x30DD},
        {0x30DE,0x30DF,0x30E0,0x30E1,0x30E2}, {0x30E9,0x30EA,0x30EB,0x30EC,0x30ED}
    };
    static const uint16_t SM_V[5] = {0x30A1,0x30A3,0x30A5,0x30A7,0x30A9};
    static const char KEYS[12] = {'k','g','s','z','t','d','n','h','b','p','m','r'};
    int r;
    if (v < 0 || v > 4) return 0;
    if (c == 'c') c = (v == 1 || v == 3) ? 's' : 'k';
    if (c == 'l') c = 'r';
    if (c == 't' && v == 1) { g2p_push_cp(out, n, max_n, 0x30C6); g2p_push_cp(out, n, max_n, 0x30A3); return 1; }
    if (c == 't' && v == 2) { g2p_push_cp(out, n, max_n, 0x30C8); g2p_push_cp(out, n, max_n, 0x30A5); return 1; }
    if (c == 'd' && v == 1) { g2p_push_cp(out, n, max_n, 0x30C7); g2p_push_cp(out, n, max_n, 0x30A3); return 1; }
    if (c == 'd' && v == 2) { g2p_push_cp(out, n, max_n, 0x30C9); g2p_push_cp(out, n, max_n, 0x30A5); return 1; }
    if (c == 'y') {
        static const uint16_t YV[5] = {0x30E4,0x30A4,0x30E6,0x30A4,0x30E8};
        g2p_push_cp(out, n, max_n, YV[v]); if (v == 3) g2p_push_cp(out, n, max_n, 0x30A7); return 1;
    }
    if (c == 'w') {
        if (v == 0) g2p_push_cp(out, n, max_n, 0x30EF);
        else if (v == 2) g2p_push_cp(out, n, max_n, 0x30A6);
        else { g2p_push_cp(out, n, max_n, 0x30A6); g2p_push_cp(out, n, max_n, SM_V[v]); }
        return 1;
    }
    if (c == 'f') { g2p_push_cp(out, n, max_n, 0x30D5); if (v != 2) g2p_push_cp(out, n, max_n, SM_V[v]); return 1; }
    if (c == 'v') { g2p_push_cp(out, n, max_n, 0x30F4); if (v != 2) g2p_push_cp(out, n, max_n, SM_V[v]); return 1; }
    if (c == 'j') {
        g2p_push_cp(out, n, max_n, 0x30B8);
        if (v == 0) g2p_push_cp(out, n, max_n, 0x30E3);
        else if (v == 2) g2p_push_cp(out, n, max_n, 0x30E5);
        else if (v == 3) g2p_push_cp(out, n, max_n, 0x30A7);
        else if (v == 4) g2p_push_cp(out, n, max_n, 0x30E7);
        return 1;
    }
    if (c == 'x') { g2p_push_cp(out, n, max_n, 0x30AF); return g2p_emit_cv('s', v, out, n, max_n); }
    for (r = 0; r < 12; r++) if (KEYS[r] == c) { g2p_push_cp(out, n, max_n, ROWS[r][v]); return 1; }
    return 0;
}

static int g2p_emit_yoon(char c, int v, uint32_t *out, int *n, int max_n) {
    static const uint16_t SM_Y[5] = {0x30E3,0,0x30E5,0x30A7,0x30E7};
    if (v == 1 || v < 0 || v > 4) return 0;
    if (c == 'j') return g2p_emit_cv('j', v, out, n, max_n);
    if (c == 'c') c = 't';
    if (c == 'l') c = 'r';
    if (c == 'f' || c == 'v') { g2p_push_cp(out, n, max_n, c=='f'?0x30D5:0x30F4); g2p_push_cp(out, n, max_n, SM_Y[v]); return 1; }
    if (c == 't') { g2p_push_cp(out, n, max_n, 0x30C1); g2p_push_cp(out, n, max_n, SM_Y[v]); return 1; }
    if (c == 'd') { g2p_push_cp(out, n, max_n, 0x30C2); g2p_push_cp(out, n, max_n, SM_Y[v]); return 1; }
    if (!g2p_emit_cv(c, 1, out, n, max_n)) return 0;
    g2p_push_cp(out, n, max_n, SM_Y[v]);
    return 1;
}

/* Match common units (if after_num==0, only unambiguous tech units like MHz/kHz/KB) */
static int g2p_try_unit(const char *orig, int len, int after_num, uint32_t *out, int *on, int max_n) {
    static const struct { const char *u; uint8_t need_num; uint16_t r[9]; } UNITS[] = {
        {"hz",   0, {0x30D8,0x30EB,0x30C4,0}},                                     /* ヘルツ */
        {"khz",  0, {0x30AD,0x30ED,0x30D8,0x30EB,0x30C4,0}},                       /* キロヘルツ */
        {"mhz",  0, {0x30E1,0x30AC,0x30D8,0x30EB,0x30C4,0}},                       /* メガヘルツ */
        {"ghz",  0, {0x30AE,0x30AC,0x30D8,0x30EB,0x30C4,0}},                       /* ギガヘルツ */
        {"kb",   0, {0x30AD,0x30ED,0x30D0,0x30A4,0x30C8,0}},                       /* キロバイト */
        {"mb",   0, {0x30E1,0x30AC,0x30D0,0x30A4,0x30C8,0}},                       /* メガバイト */
        {"gb",   0, {0x30AE,0x30AC,0x30D0,0x30A4,0x30C8,0}},                       /* ギガバイト */
        {"tb",   0, {0x30C6,0x30E9,0x30D0,0x30A4,0x30C8,0}},                       /* テラバイト */
        {"bps",  0, {0x30D3,0x30FC,0x30D4,0x30FC,0x30A8,0x30B9,0}},                /* ビーピーエス */
        {"kbps", 0, {0x30AD,0x30ED,0x30D3,0x30FC,0x30D4,0x30FC,0x30A8,0x30B9,0}},  /* キロビーピーエス */
        {"mbps", 0, {0x30E1,0x30AC,0x30D3,0x30FC,0x30D4,0x30FC,0x30A8,0x30B9,0}},  /* メガビーピーエス */
        {"fps",  0, {0x30A8,0x30D5,0x30D4,0x30FC,0x30A8,0x30B9,0}},                /* エフピーエス */
        {"db",   0, {0x30C7,0x30B7,0x30D9,0x30EB,0}},                              /* デシベル */
        {"ms",   1, {0x30DF,0x30EA,0x30D3,0x30E7,0x30A6,0}},                       /* ミリビョウ */
        {"mm",   1, {0x30DF,0x30EA,0x30E1,0x30FC,0x30C8,0x30EB,0}},                /* ミリメートル */
        {"cm",   1, {0x30BB,0x30F3,0x30C1,0x30E1,0x30FC,0x30C8,0x30EB,0}},         /* センチメートル */
        {"km",   1, {0x30AD,0x30ED,0x30E1,0x30FC,0x30C8,0x30EB,0}},                /* キロメートル */
        {"mg",   1, {0x30DF,0x30EA,0x30B0,0x30E9,0x30E0,0}},                       /* ミリグラム */
        {"kg",   1, {0x30AD,0x30ED,0x30B0,0x30E9,0x30E0,0}},                       /* キログラム */
        {"ml",   1, {0x30DF,0x30EA,0x30EA,0x30C3,0x30C8,0x30EB,0}},                /* ミリリットル */
        {"m",    1, {0x30E1,0x30FC,0x30C8,0x30EB,0}},                              /* メートル */
        {"g",    1, {0x30B0,0x30E9,0x30E0,0}},                                     /* グラム */
        {"l",    1, {0x30EA,0x30C3,0x30C8,0x30EB,0}},                              /* リットル */
        {"w",    1, {0x30EF,0x30C3,0x30C8,0}},                                     /* ワット */
        {"v",    1, {0x30DC,0x30EB,0x30C8,0}},                                     /* ボルト */
        {"a",    1, {0x30A2,0x30F3,0x30DA,0x30A2,0}},                              /* アンペア */
    };
    if (len < 1 || len > 4) return 0;
    char lw[6];
    int i;
    for (i = 0; i < len; i++) lw[i] = g2p_tolower((uint8_t)orig[i]);
    lw[len] = '\0';
    for (i = 0; i < (int)(sizeof(UNITS) / sizeof(UNITS[0])); i++) {
        if (UNITS[i].need_num && !after_num) continue;
        if (strcmp(lw, UNITS[i].u) == 0) {
            g2p_push_u16_str(out, on, max_n, UNITS[i].r);
            return 1;
        }
    }
    return 0;
}

static void g2p_ascii_to_kata(const char *orig, int len, int after_num, uint32_t *out, int *on, int max_n) {
    if (g2p_try_unit(orig, len, after_num, out, on, max_n)) return;
    static const uint16_t ALPHA_SPELL[26][6] = {
        {0x30A8,0x30FC,0},{0x30D3,0x30FC,0},{0x30B7,0x30FC,0},{0x30C7,0x30A3,0x30FC,0},{0x30A4,0x30FC,0},
        {0x30A8,0x30D5,0},{0x30B8,0x30FC,0},{0x30A8,0x30A4,0x30C1,0},{0x30A2,0x30A4,0},{0x30B8,0x30A7,0x30FC,0},
        {0x30B1,0x30FC,0},{0x30A8,0x30EB,0},{0x30A8,0x30E0,0},{0x30A8,0x30CC,0},{0x30AA,0x30FC,0},
        {0x30D4,0x30FC,0},{0x30AD,0x30E5,0x30FC,0},{0x30A2,0x30FC,0x30EB,0},{0x30A8,0x30B9,0},{0x30C6,0x30A3,0x30FC,0},
        {0x30E6,0x30FC,0},{0x30D6,0x30A4,0},{0x30C0,0x30D6,0x30EA,0x30E5,0x30FC,0},{0x30A8,0x30C3,0x30AF,0x30B9,0},
        {0x30EF,0x30A4,0},{0x30BC,0x30C3,0x30C8,0}
    };
    static const uint16_t VOWEL_K[5] = {0x30A2,0x30A4,0x30A6,0x30A8,0x30AA};
    static const uint16_t CODA_K[26] = {
        0x30A2,0x30D6,0x30AF,0x30C9,0x30A8,0x30D5,0x30B0,0,0x30A4,0x30B8,0x30AF,0x30EB,0x30E0,
        0x30F3,0x30AA,0x30D7,0x30AF,0x30EB,0x30B9,0x30C8,0x30A6,0x30D6,0x30A6,0,0x30A4,0x30BA
    };
    int i, has_v = 0, all_up = 1;
    if (len <= 0) return;
    for (i = 0; i < len; i++) {
        char lc = g2p_tolower((uint8_t)orig[i]);
        if (g2p_is_vowel(lc)) has_v = 1;
        if (!(orig[i] >= 'A' && orig[i] <= 'Z')) all_up = 0;
    }
    if (len == 1 || !has_v || (all_up && len <= 3)) {
        for (i = 0; i < len; i++) {
            int idx = g2p_tolower((uint8_t)orig[i]) - 'a';
            if (idx >= 0 && idx < 26) g2p_push_u16_str(out, on, max_n, ALPHA_SPELL[idx]);
        }
        return;
    }
    char w[64];
    int wn = len < 63 ? len : 63;
    for (i = 0; i < wn; i++) w[i] = g2p_tolower((uint8_t)orig[i]);
    w[wn] = '\0';
    for (i = 0; i < wn; ) {
        int rem = wn - i;
        char c0 = w[i], c1 = rem > 1 ? w[i+1] : 0, c2 = rem > 2 ? w[i+2] : 0;
        if (rem >= 4 && (c0=='t'||c0=='s') && memcmp(w+i+1, "ion", 3)==0) {
            g2p_push_cp(out, on, max_n, 0x30B7); g2p_push_cp(out, on, max_n, 0x30E7); g2p_push_cp(out, on, max_n, 0x30F3);
            i += 4; continue;
        }
        if (rem >= 3 && c0=='g' && c1=='h' && c2=='t') { g2p_push_cp(out, on, max_n, 0x30C8); i += 3; continue; }
        if (rem >= 3 && c0=='t' && c1=='c' && c2=='h') { g2p_push_cp(out, on, max_n, 0x30C3); i++; continue; }
        if (rem >= 2 && c0 == c1 && !g2p_is_vowel(c0)) {
            if (c0 == 'n') { g2p_push_cp(out, on, max_n, 0x30F3); i++; continue; }
            if (c0 == 'l' || c0 == 'm' || c0 == 'r' || c0 == 'f') { i++; continue; }
            if (rem >= 3 && (g2p_is_vowel(c2) || c2=='h' || c2=='y' || c2=='r')) g2p_push_cp(out, on, max_n, 0x30C3);
            i++; continue;
        }
        if (rem >= 2) {
            int v2 = g2p_vidx(c2);
            if (c0=='s' && c1=='h') {
                if (v2 >= 0) { if (v2==1) g2p_push_cp(out, on, max_n, 0x30B7); else g2p_emit_yoon('s', v2, out, on, max_n); i += 3; continue; }
                g2p_push_cp(out, on, max_n, 0x30B7); g2p_push_cp(out, on, max_n, 0x30E5); i += 2; continue;
            }
            if (c0=='c' && c1=='h') {
                if (v2 >= 0) { if (v2==1) g2p_push_cp(out, on, max_n, 0x30C1); else g2p_emit_yoon('t', v2, out, on, max_n); i += 3; continue; }
                g2p_push_cp(out, on, max_n, 0x30C1); i += 2; continue;
            }
            if (c0=='t' && c1=='h') {
                if (v2 >= 0) { g2p_emit_cv(v2==3 && rem==3 ? 'z' : 's', v2==3 && rem==3 ? 0 : v2, out, on, max_n); i += 3; continue; }
                g2p_push_cp(out, on, max_n, 0x30B9); i += 2; continue;
            }
            if (c0=='p' && c1=='h') {
                if (v2 >= 0) { g2p_emit_cv('f', v2, out, on, max_n); i += 3; continue; }
                g2p_push_cp(out, on, max_n, 0x30D5); i += 2; continue;
            }
            if (c1=='y' && v2 >= 0 && g2p_emit_yoon(c0, v2, out, on, max_n)) { i += 3; continue; }
            if (c1=='y' && v2 < 0 && g2p_emit_cv(c0, 1, out, on, max_n)) { i += 2; continue; }
            if (c0=='c' && c1=='k') { g2p_push_cp(out, on, max_n, 0x30AF); i += 2; continue; }
            if (c0=='n' && c1=='g' && v2 < 0) { g2p_push_cp(out, on, max_n, 0x30F3); g2p_push_cp(out, on, max_n, 0x30B0); i += 2; continue; }
            if (c0=='e' && c1=='e') { g2p_push_cp(out, on, max_n, 0x30A4); g2p_push_cp(out, on, max_n, 0x30FC); i += 2; continue; }
            if (c0=='o' && c1=='o') { g2p_push_cp(out, on, max_n, 0x30A6); g2p_push_cp(out, on, max_n, 0x30FC); i += 2; continue; }
            int v1 = g2p_vidx(c1);
            if (v1 >= 0 && g2p_emit_cv(c0, v1, out, on, max_n)) { i += 2; continue; }
        }
        int v0 = g2p_vidx(c0);
        if (v0 >= 0) { g2p_push_cp(out, on, max_n, VOWEL_K[v0]); i++; continue; }
        if (c0 == 'r' && i > 0 && g2p_is_vowel(w[i-1]) && (i + 1 >= wn || !g2p_is_vowel(w[i+1]))) {
            g2p_push_cp(out, on, max_n, 0x30FC); i++; continue;
        }
        int idx = c0 - 'a';
        if (idx >= 0 && idx < 26 && CODA_K[idx]) g2p_push_cp(out, on, max_n, CODA_K[idx]);
        i++;
    }
}

static void g2p_push_four(int v, uint32_t *out, int *on, int max_n) {
    static const uint16_t DIG_K[10][4] = {
        {0x30BC,0x30ED,0},{0x30A4,0x30C1,0},{0x30CB,0},{0x30B5,0x30F3,0},{0x30E8,0x30F3,0},
        {0x30B4,0},{0x30ED,0x30AF,0},{0x30CA,0x30CA,0},{0x30CF,0x30C1,0},{0x30AD,0x30E5,0x30FC,0}
    };
    static const uint16_t UK[4][4] = {
        {0x30BB,0x30F3,0},{0x30D2,0x30E3,0x30AF,0},{0x30B8,0x30E5,0x30FC,0},{0}
    };
    static const int U[4] = {1000, 100, 10, 1};
    int i;
    for (i = 0; i < 4; i++) {
        int q = v / U[i]; v %= U[i];
        if (q) {
            if (!(q == 1 && UK[i][0])) g2p_push_u16_str(out, on, max_n, DIG_K[q]);
            if (UK[i][0]) g2p_push_u16_str(out, on, max_n, UK[i]);
        }
    }
}

/* Decode Shift-JIS (CP932) or UTF-8 (including kanji!) to Unicode codepoints */
static int g2p_is_utf8(const char *s) {
    const uint8_t *p = (const uint8_t *)s;
    int has_mb = 0;
    while (*p) {
        if (*p < 0x80) { p++; continue; }
        if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            has_mb = 1; p += 3;
        } else return 0;
    }
    return has_mb;
}

static int g2p_decode_input(const char *s, uint32_t *out, int max_out) {
    const uint8_t *p = (const uint8_t *)s;
    int n = 0;
    if (g2p_is_utf8(s)) {
        while (*p && n < max_out) {
            uint32_t c = *p;
            if (c < 0x80) { out[n++] = c; p++; }
            else if ((c & 0xF0) == 0xE0 && p[1] && p[2]) {
                out[n++] = ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
                p += 3;
            } else p++;
        }
        return n;
    }
    while (*p && n < max_out) {
        uint8_t b0 = *p++;
        if (b0 < 0x80) {
            out[n++] = b0;
        } else if ((b0 >= 0x81 && b0 <= 0x9F) || (b0 >= 0xE0 && b0 <= 0xFC)) {
            uint8_t b1 = *p;
            if (!b1) break;
            p++;
            uint16_t sj = (uint16_t)((b0 << 8) | b1);
            if (sj >= 0x829F && sj <= 0x82F1) out[n++] = 0x3041 + (sj - 0x829F);
            else if (sj >= 0x8340 && sj <= 0x837E) out[n++] = 0x30A1 + (sj - 0x8340);
            else if (sj >= 0x8380 && sj <= 0x8396) out[n++] = 0x30A1 + (sj - 0x8341);
            else if (sj >= 0x824F && sj <= 0x8258) out[n++] = '0' + (sj - 0x824F);
            else if (sj >= 0x8260 && sj <= 0x8279) out[n++] = 'A' + (sj - 0x8260);
            else if (sj >= 0x8281 && sj <= 0x829A) out[n++] = 'a' + (sj - 0x8281);
            else if (sj == 0x815B) out[n++] = 0x30FC;
            else if (sj == 0x8158) out[n++] = 0x3005; /* 々 */
            else if (sj == 0x8141) out[n++] = 0x3001;
            else if (sj == 0x8142) out[n++] = 0x3002;
            else if (sj == 0x8140) out[n++] = 0x3000;
            else if (sj == 0x8148) out[n++] = 0xFF1F;
            else if (sj == 0x8149) out[n++] = 0xFF01;
            else {
                int pos = g2p_bsearch_u16(G2P_SJ_KEY, G2P_N_SJ, sj);
                if (pos >= 0) out[n++] = G2P_SJ_UNI[pos];
            }
        }
    }
    return n;
}

typedef struct { uint16_t k[4]; uint16_t r[7]; } G2PJuku;
static const G2PJuku G2P_JUKUS[] = {
    {{0x4E8C,0x5341,0x6B73,0},{0x30CF,0x30BF,0x30C1,0}},             /* 二十歳 -> ハタチ */
    {{0x4E8C,0x5341,0x65E5,0},{0x30CF,0x30C4,0x30AB,0}},             /* 二十日 -> ハツカ */
    {{0x53EF,0x611B,0x3044,0},{0x30AB,0x30EF,0x30A4,0x30FC,0}},      /* 可愛い -> カワイー */
    {{0x9762,0x767D,0x3044,0},{0x30AA,0x30E2,0x30B7,0x30ED,0x30A4,0}}, /* 面白い -> オモシロイ */
    {{0x5927,0x4E08,0x592B,0},{0x30C0,0x30A4,0x30B8,0x30E7,0x30FC,0x30D6,0}}, /* 大丈夫 -> ダイジョーブ */
    {{0x4ECA,0x65E5,0},{0x30AD,0x30E7,0x30FC,0}},                    /* 今日 -> キョー */
    {{0x660E,0x65E5,0},{0x30A2,0x30B7,0x30BF,0}},                    /* 明日 -> アシタ */
    {{0x6628,0x65E5,0},{0x30AD,0x30CE,0x30FC,0}},                    /* 昨日 -> キノー */
    {{0x4ECA,0x5E74,0},{0x30B3,0x30C8,0x30B7,0}},                    /* 今年 -> コトシ */
    {{0x65E5,0x672C,0},{0x30CB,0x30DB,0x30F3,0}},                    /* 日本 -> ニホン */
    {{0x5927,0x4EBA,0},{0x30AA,0x30C8,0x30CA,0}},                    /* 大人 -> オトナ */
    {{0x4E00,0x4EBA,0},{0x30D2,0x30C8,0x30EA,0}},                    /* 一人 -> ヒトリ */
    {{0x4E8C,0x4EBA,0},{0x30D5,0x30BF,0x30EA,0}},                    /* 二人 -> フタリ */
    {{0x53CB,0x9054,0},{0x30C8,0x30E2,0x30C0,0x30C1,0}},             /* 友達 -> トモダチ */
    {{0x6642,0x8A08,0},{0x30C8,0x30B1,0x30FC,0}},                    /* 時計 -> トケー */
    {{0x773C,0x93E1,0},{0x30E1,0x30AC,0x30CD,0}},                    /* 眼鏡 -> メガネ */
    {{0x4E0A,0x624B,0},{0x30B8,0x30E7,0x30FC,0x30BA,0}},             /* 上手 -> ジョーズ */
    {{0x4E0B,0x624B,0},{0x30D8,0x30BF,0}},                           /* 下手 -> ヘタ */
    {{0x4ECA,0x671D,0},{0x30B1,0x30B5,0}},                           /* 今朝 -> ケサ */
    {{0x7530,0x820E,0},{0x30A4,0x30CA,0x30AB,0}},                    /* 田舎 -> イナカ */
    {{0x571F,0x7523,0},{0x30DF,0x30E4,0x30B2,0}},                    /* 土産 -> ミヤゲ */
    {{0x90E8,0x5C4B,0},{0x30D8,0x30E4,0}},                           /* 部屋 -> ヘヤ */
    {{0x7B11,0x9854,0},{0x30A8,0x30AC,0x30AA,0}},                    /* 笑顔 -> エガオ */
    {{0x7D05,0x8449,0},{0x30E2,0x30DF,0x30B8,0}},                    /* 紅葉 -> モミジ */
    {{0x6885,0x96E8,0},{0x30C4,0x30E6,0}},                           /* 梅雨 -> ツユ */
    {{0x76F8,0x64B2,0},{0x30B9,0x30E2,0x30FC,0}},                    /* 相撲 -> スモー */
    {{0x6D74,0x8863,0},{0x30E6,0x30AB,0x30BF,0}},                    /* 浴衣 -> ユカタ */
    {{0x7D20,0x6575,0},{0x30B9,0x30C6,0x30AD,0}},                    /* 素敵 -> ステキ */
    {{0x7DBA,0x9E97,0},{0x30AD,0x30EC,0x30FC,0}},                    /* 綺麗 -> キレー */
    {{0x4EE5,0x4E0B,0},{0x30A4,0x30AB,0}},                           /* 以下 -> イカ */
    {{0x4EE5,0x4E0A,0},{0x30A4,0x30B8,0x30E7,0x30FC,0}},             /* 以上 -> イジョー */
    {{0x4EE5,0x5916,0},{0x30A4,0x30AC,0x30A4,0}},                    /* 以外 -> イガイ */
    {{0x4EE5,0x5185,0},{0x30A4,0x30CA,0x30A4,0}},                    /* 以内 -> イナイ */
    {{0x97F3,0x58F0,0},{0x30AA,0x30F3,0x30BB,0x30FC,0}},             /* 音声 -> オンセー */
    {{0x5408,0x6210,0},{0x30B4,0x30FC,0x30BB,0x30FC,0}},             /* 合成 -> ゴーセー */
    {{0x5834,0x5408,0},{0x30D0,0x30A2,0x30A4,0}},                    /* 場合 -> バアイ */
    {{0x5927,0x58F0,0},{0x30AA,0x30FC,0x30B4,0x30A8,0}},             /* 大声 -> オーゴエ */
    {{0x4E8C,0x65E5,0},{0x30D5,0x30C4,0x30AB,0}},                    /* 二日 -> フツカ */
    {{0x4E09,0x65E5,0},{0x30DF,0x30C3,0x30AB,0}},                    /* 三日 -> ミッカ */
    {{0x56DB,0x65E5,0},{0x30E8,0x30C3,0x30AB,0}},                    /* 四日 -> ヨッカ */
    {{0x4E94,0x65E5,0},{0x30A4,0x30C4,0x30AB,0}},                    /* 五日 -> イツカ */
    {{0x516D,0x65E5,0},{0x30E0,0x30A4,0x30AB,0}},                    /* 六日 -> ムイカ */
    {{0x4E03,0x65E5,0},{0x30CA,0x30CE,0x30AB,0}},                    /* 七日 -> ナノカ */
    {{0x516B,0x65E5,0},{0x30E8,0x30FC,0x30AB,0}},                    /* 八日 -> ヨーカ */
    {{0x4E5D,0x65E5,0},{0x30B3,0x30B3,0x30CE,0x30AB,0}},             /* 九日 -> ココノカ */
    {{0x5341,0x65E5,0},{0x30C8,0x30FC,0x30AB,0}}                     /* 十日 -> トーカ */
};

/* Check if input contains kanji, digits, or ASCII letters (needs G2P) */
static int g2p_needs_run(const uint32_t *raw, int n) {
    int i;
    for (i = 0; i < n; i++) {
        uint32_t c = raw[i];
        if (g2p_is_kanji(c) || (c >= '0' && c <= '9') || g2p_is_alpha(c) || (c >= 0xFF10 && c <= 0xFF5A))
            return 1;
    }
    return 0;
}

/* Convert Shift-JIS or UTF-8 Japanese text -> accented Katakana codepoints in out_cp */
static int awa_g2p_convert_cp_ex(const char *input, uint32_t *out_cp, int max_out, int force) {
    static uint32_t raw[G2P_MAX_CP], s[G2P_MAX_CP], tbuf[G2P_MAX_CP];
    typedef struct { uint32_t ch; uint16_t off; uint8_t len; uint8_t pause; } G2PTok;
    static G2PTok toks[G2P_MAX_CP];
    static uint32_t cur[G2P_MAX_CP];

    int raw_n = g2p_decode_input(input, raw, G2P_MAX_CP);
    if (raw_n <= 0) return 0;

    /* If pure kana/punctuation with no kanji/alnum (and not forced), return decoded codepoints directly! */
    if (!force && !g2p_needs_run(raw, raw_n)) {
        int n = raw_n < max_out ? raw_n : max_out;
        memcpy(out_cp, raw, (size_t)n * sizeof(uint32_t));
        return n;
    }

    /* Normalize numbers, ASCII, fullwidth alnum, 々 */
    int sn = 0, i;
    for (i = 0; i < raw_n; i++) {
        uint32_t c = raw[i];
        if (c >= 0xFF10 && c <= 0xFF19) raw[i] = '0' + (c - 0xFF10);
        else if (c >= 0xFF21 && c <= 0xFF3A) raw[i] = 'A' + (c - 0xFF21);
        else if (c >= 0xFF41 && c <= 0xFF5A) raw[i] = 'a' + (c - 0xFF41);
    }
    static const uint16_t DIG_K[10][4] = {
        {0x30BC,0x30ED,0},{0x30A4,0x30C1,0},{0x30CB,0},{0x30B5,0x30F3,0},{0x30E8,0x30F3,0},
        {0x30B4,0},{0x30ED,0x30AF,0},{0x30CA,0x30CA,0},{0x30CF,0x30C1,0},{0x30AD,0x30E5,0x30FC,0}
    };
    static const uint16_t MAN_K[3] = {0x30DE,0x30F3,0};
    static const uint16_t TEN_K[3] = {0x30C6,0x30F3,0};
    for (i = 0; i < raw_n; ) {
        uint32_t c = raw[i];
        if (c >= '0' && c <= '9') {
            uint32_t val = 0; int len = 0, lead0 = (c == '0'), j = i;
            while (j < raw_n) {
                uint32_t x = raw[j];
                if (x >= '0' && x <= '9') { if (len < 8) val = val * 10 + (x - '0'); len++; j++; }
                else if (x == ',' && j + 1 < raw_n && raw[j + 1] >= '0' && raw[j + 1] <= '9') j++;
                else break;
            }
            if (len > 8 || (len > 1 && lead0)) {
                int k; for (k = i; k < j; k++) if (raw[k] >= '0' && raw[k] <= '9') g2p_push_u16_str(s, &sn, G2P_MAX_CP, DIG_K[raw[k] - '0']);
            } else if (val == 0) {
                g2p_push_u16_str(s, &sn, G2P_MAX_CP, DIG_K[0]);
            } else {
                uint32_t man = val / 10000UL; val %= 10000UL;
                if (man) { g2p_push_four((int)man, s, &sn, G2P_MAX_CP); g2p_push_u16_str(s, &sn, G2P_MAX_CP, MAN_K); }
                if (val) g2p_push_four((int)val, s, &sn, G2P_MAX_CP);
            }
            if (j + 1 < raw_n && raw[j] == '.' && raw[j + 1] >= '0' && raw[j + 1] <= '9') {
                g2p_push_u16_str(s, &sn, G2P_MAX_CP, TEN_K);
                j++;
                while (j < raw_n && raw[j] >= '0' && raw[j] <= '9') { g2p_push_u16_str(s, &sn, G2P_MAX_CP, DIG_K[raw[j] - '0']); j++; }
            }
            /* Counter kanji immediately after digits (works even without DIC.DAT, e.g. 2026年 -> ネン) */
            if (j < raw_n && g2p_is_kanji(raw[j])) {
                static const struct { uint16_t k; uint16_t r[4]; } CNT[] = {
                    {0x5E74, {0x30CD,0x30F3,0}},        /* 年 -> ネン */
                    {0x6708, {0x30AC,0x30C4,0}},        /* 月 -> ガツ */
                    {0x65E5, {0x30CB,0x30C1,0}},        /* 日 -> ニチ */
                    {0x6642, {0x30B8,0}},               /* 時 -> ジ */
                    {0x5206, {0x30D5,0x30F3,0}},        /* 分 -> フン */
                    {0x79D2, {0x30D3,0x30E7,0x30A6,0}}, /* 秒 -> ビョウ */
                    {0x5186, {0x30A8,0x30F3,0}},        /* 円 -> エン */
                    {0x4EBA, {0x30CB,0x30F3,0}},        /* 人 -> ニン */
                    {0x56DE, {0x30AB,0x30A4,0}},        /* 回 -> カイ */
                    {0x500B, {0x30B3,0}},               /* 個 -> コ */
                    {0x679A, {0x30DE,0x30A4,0}},        /* 枚 -> マイ */
                    {0x672C, {0x30DB,0x30F3,0}},        /* 本 -> ホン */
                    {0x6B73, {0x30B5,0x30A4,0}},        /* 歳 -> サイ */
                    {0x756A, {0x30D0,0x30F3,0}},        /* 番 -> バン */
                };
                int ci;
                for (ci = 0; ci < (int)(sizeof(CNT) / sizeof(CNT[0])); ci++) {
                    if (CNT[ci].k == raw[j]) {
                        g2p_push_u16_str(s, &sn, G2P_MAX_CP, CNT[ci].r);
                        j++;
                        break;
                    }
                }
            } else if (j < raw_n && g2p_is_alpha(raw[j])) {
                int k = j;
                while (k < raw_n && g2p_is_alpha(raw[k])) k++;
                char ubuf[8];
                int ulen = k - j, ui;
                if (ulen <= 4) {
                    for (ui = 0; ui < ulen; ui++) ubuf[ui] = (char)raw[j + ui];
                    if (g2p_try_unit(ubuf, ulen, 1, s, &sn, G2P_MAX_CP)) j = k;
                }
            }
            i = j; continue;
        }
        if (g2p_is_alpha(c)) {
            int j = i;
            while (j < raw_n && g2p_is_alpha(raw[j])) j++;
            char buf[64];
            int k, n = (j - i < 63) ? (j - i) : 63;
            for (k = 0; k < n; k++) buf[k] = (char)raw[i + k];
            g2p_ascii_to_kata(buf, n, 0, s, &sn, G2P_MAX_CP);
            if (j + 1 < raw_n && (raw[j] == ' ' || raw[j] == '-') && g2p_is_alpha(raw[j + 1])) {
                g2p_push_cp(s, &sn, G2P_MAX_CP, '/'); j++;
            }
            i = j; continue;
        }
        if (c == 0x3005 && sn > 0 && g2p_is_kanji(s[sn - 1])) g2p_push_cp(s, &sn, G2P_MAX_CP, s[sn - 1]);
        else g2p_push_cp(s, &sn, G2P_MAX_CP, c);
        i++;
    }

    /* Tokenize + jukujikun + kanji reading disambiguation */
    int n_toks = 0, tlen = 0;
    int n_jukus = (int)(sizeof(G2P_JUKUS) / sizeof(G2P_JUKUS[0]));
    for (i = 0; i < sn && n_toks < G2P_MAX_CP; ) {
        int hit = 0, ji;
        for (ji = 0; ji < n_jukus; ji++) {
            const uint16_t *jk = G2P_JUKUS[ji].k;
            int kl = 0; while (jk[kl]) kl++;
            if (i + kl <= sn) {
                int eq = 1, j;
                for (j = 0; j < kl; j++) if (s[i + j] != jk[j]) { eq = 0; break; }
                if (eq) {
                    const uint16_t *jr = G2P_JUKUS[ji].r;
                    int off = tlen, rl = 0;
                    while (jr[rl] && tlen < G2P_MAX_CP) { tbuf[tlen++] = jr[rl++]; }
                    toks[n_toks].ch = s[i]; toks[n_toks].off = (uint16_t)off;
                    toks[n_toks].len = (uint8_t)rl; toks[n_toks].pause = 0; n_toks++;
                    i += kl; hit = 1; break;
                }
            }
        }
        if (hit) continue;
        uint32_t ch = s[i];
        if (ch == '/') {
            toks[n_toks].ch = ch; toks[n_toks].off = 0; toks[n_toks].len = 0; toks[n_toks].pause = 0; n_toks++;
            i++; continue;
        }
        if (ch==0x3001||ch==','||ch==0x3002||ch=='.'||ch==0xFF01||ch=='!'||ch==0xFF1F||ch=='?') {
            toks[n_toks].ch = ch; toks[n_toks].off = 0; toks[n_toks].len = 0; toks[n_toks].pause = 1; n_toks++;
            i++; continue;
        }
        if (g2p_is_hira(ch)) {
            uint32_t k = ch + 0x60;
            if (ch == 0x306F) {
                uint32_t pr = i > 0 ? s[i - 1] : 0, nx = i + 1 < sn ? s[i + 1] : 0;
                int p_part = g2p_is_kanji(pr) || g2p_is_kata(pr) || pr==0x3057||pr==0x308C||pr==0x306E||pr==0x3053||pr==0x305D||pr==0x3042||
                             pr==0x306B||pr==0x3067||pr==0x3066||pr==0x3068||pr==0x3082||pr==0x3093||pr==0x304B||pr==0x306A;
                int n_part = nx==0x3001||nx==0x3002||nx==' '||g2p_is_kanji(nx);
                if (i > 0 && (p_part || n_part) && !((pr==0x304A||pr==0x3053) && nx==0x3088)) k = 0x30EF;
            } else if (ch == 0x3078 && i > 0 && (g2p_is_kanji(s[i - 1]) || g2p_is_kata(s[i - 1]) || s[i - 1]==0x306E || s[i - 1]==0x3068)) {
                k = 0x30A8;
            } else if (ch == 0x3092) k = 0x30AA;
            int off = tlen; if (tlen < G2P_MAX_CP) tbuf[tlen++] = k;
            toks[n_toks].ch = ch; toks[n_toks].off = (uint16_t)off; toks[n_toks].len = 1; toks[n_toks].pause = 0; n_toks++;
        } else if (g2p_is_kata(ch)) {
            int off = tlen; if (tlen < G2P_MAX_CP) tbuf[tlen++] = ch;
            toks[n_toks].ch = ch; toks[n_toks].off = (uint16_t)off; toks[n_toks].len = 1; toks[n_toks].pause = 0; n_toks++;
        } else if (g2p_is_kanji(ch)) {
            int ki = g2p_bsearch_u16(G2P_CPS, G2P_N_K, (uint16_t)ch);
            if (ki >= 0) {
                int nc = G2P_K_NC[ki], chosen = 0;
                if (nc > 1) {
                    int adj_k = (i > 0 && g2p_is_kanji(s[i - 1])) || (i + 1 < sn && g2p_is_kanji(s[i + 1]));
                    int def_ci = adj_k ? 0 : 1;
                    chosen = def_ci;
                    uint32_t cp_p = i > 0 ? s[i - 1] : 0, cp_n = i + 1 < sn ? s[i + 1] : 0;
                    uint16_t hs[3];
                    hs[0] = g2p_ctx_hash16(3, cp_p, ch, cp_n);
                    hs[1] = g2p_ctx_hash16(2, 0, ch, cp_n);
                    hs[2] = g2p_ctx_hash16(1, cp_p, ch, 0);
                    int t;
                    if (nc == 2) {
                        for (t = 0; t < 3; t++) {
                            if (g2p_bsearch_u16(G2P_OV2_KEYS, G2P_N_OV2, hs[t]) >= 0) { chosen = 1 - def_ci; break; }
                        }
                    } else {
                        for (t = 0; t < 3; t++) {
                            int pos = g2p_bsearch_u16(G2P_OV3_KEYS, G2P_N_OV3, hs[t]);
                            if (pos >= 0 && G2P_OV3_VALS[pos] < nc) { chosen = G2P_OV3_VALS[pos]; break; }
                        }
                    }
                }
                int rid = G2P_K_RIDS[G2P_K_OFF[ki] + chosen];
                int off = tlen, rl = G2P_R_LEN[rid], j;
                for (j = 0; j < rl && tlen < G2P_MAX_CP; j++) {
                    tbuf[tlen++] = g2p_kana_id_to_cp(G2P_R_BUF[G2P_R_OFF[rid] + j]);
                }
                toks[n_toks].ch = ch; toks[n_toks].off = (uint16_t)off;
                toks[n_toks].len = (uint8_t)rl; toks[n_toks].pause = 0; n_toks++;
            }
        }
        i++;
    }

    /* Accent phrase assembly -> out_cp */
    int on = 0, cur_n = 0, cur_fall = -1, pending_pause = 0, has_out = 0;
    int idx;
    for (idx = 0; idx < n_toks; idx++) {
        if (toks[idx].pause || toks[idx].ch == '/') {
            if (cur_n > 0) {
                int k;
                if (has_out) g2p_push_cp(out_cp, &on, max_out, pending_pause ? '_' : '/');
                for (k = 0; k < cur_n; k++) {
                    if (cur_fall > 0 && k == cur_fall) g2p_push_cp(out_cp, &on, max_out, '\'');
                    g2p_push_cp(out_cp, &on, max_out, cur[k]);
                }
                if (cur_fall > 0 && cur_fall == cur_n) g2p_push_cp(out_cp, &on, max_out, '\'');
                has_out = 1; pending_pause = 0; cur_n = 0; cur_fall = -1;
            }
            if (toks[idx].pause) pending_pause = 1;
            continue;
        }
        if (toks[idx].len == 0) continue;
        uint32_t ch = toks[idx].ch;
        uint32_t cp_p = idx > 0 ? toks[idx - 1].ch : 0, cp_n = idx + 1 < n_toks ? toks[idx + 1].ch : 0;
        int act = 0, t;
        uint16_t hs[3];
        hs[0] = g2p_ctx_hash16(6, cp_p, ch, cp_n);
        hs[1] = g2p_ctx_hash16(5, 0, ch, cp_n);
        hs[2] = g2p_ctx_hash16(4, cp_p, ch, 0);
        for (t = 0; t < 3; t++) {
            int pos = g2p_bsearch_u16(G2P_AC_KEYS, G2P_N_AC, hs[t]);
            if (pos >= 0) { act = G2P_AC_VALS[pos]; break; }
        }
        int is_head = (act >> 2) & 1, fall = act & 3;
        if (idx > 0 && cur_n > 0 && (g2p_is_kanji(ch) || g2p_is_kata(ch))) {
            uint32_t p = toks[idx - 1].ch;
            if (p==0x306F||p==0x304C||p==0x3092||p==0x306B||p==0x3067||p==0x3068||p==0x3078||p==0x3082) is_head = 1;
        }
        if (ch == 0x307E && idx + 1 < n_toks && (toks[idx + 1].ch == 0x3059 || toks[idx + 1].ch == 0x3057)) fall = 1;
        else if (ch == 0x305B && idx > 0 && toks[idx - 1].ch == 0x307E && idx + 1 < n_toks && toks[idx + 1].ch == 0x3093) fall = 1;
        if (is_head && cur_n > 0) {
            int k;
            if (has_out) g2p_push_cp(out_cp, &on, max_out, pending_pause ? '_' : '/');
            for (k = 0; k < cur_n; k++) {
                if (cur_fall > 0 && k == cur_fall) g2p_push_cp(out_cp, &on, max_out, '\'');
                g2p_push_cp(out_cp, &on, max_out, cur[k]);
            }
            if (cur_fall > 0 && cur_fall == cur_n) g2p_push_cp(out_cp, &on, max_out, '\'');
            has_out = 1; pending_pause = 0; cur_n = 0; cur_fall = -1;
        }
        if (fall > 0 && cur_fall < 0) {
            int k = fall < toks[idx].len ? fall : toks[idx].len;
            uint32_t sc = (k < toks[idx].len) ? tbuf[toks[idx].off + k] : 0;
            if (sc==0x30A1||sc==0x30A3||sc==0x30A5||sc==0x30A7||sc==0x30A9||sc==0x30E3||sc==0x30E5||sc==0x30E7||sc==0x30EE) k++;
            cur_fall = cur_n + k;
        }
        {
            int j;
            for (j = 0; j < toks[idx].len && cur_n < G2P_MAX_CP; j++) cur[cur_n++] = tbuf[toks[idx].off + j];
        }
    }
    if (cur_n > 0) {
        int k;
        if (has_out) g2p_push_cp(out_cp, &on, max_out, pending_pause ? '_' : '/');
        for (k = 0; k < cur_n; k++) {
            if (cur_fall > 0 && k == cur_fall) g2p_push_cp(out_cp, &on, max_out, '\'');
            g2p_push_cp(out_cp, &on, max_out, cur[k]);
        }
        if (cur_fall > 0 && cur_fall == cur_n) g2p_push_cp(out_cp, &on, max_out, '\'');
    }
    for (i = sn - 1; i >= 0; i--) {
        if (s[i]=='?'||s[i]==0xFF1F) { g2p_push_cp(out_cp, &on, max_out, 0xFF1F); break; }
        if (s[i]=='!'||s[i]==0xFF01) { g2p_push_cp(out_cp, &on, max_out, 0xFF01); break; }
        if (s[i]!=' '&&s[i]!='\n'&&s[i]!='\r') break;
    }
    return on;
}

#endif /* AWA_G2P_SJIS_H */
