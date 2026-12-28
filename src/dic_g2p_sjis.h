/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * dic_g2p_sjis.h - Fast external Shift-JIS dictionary (DIC.DAT) pre-resolver
 * Built from SudachiDict (Apache License 2.0): 14,000 kanji compounds/okurigana
 * + 3,758 single kanji in native MC68000 Big-Endian format (~225 KB).
 * Runs in O(L log N) (~0.02-0.05 sec on MC68000).
 */
#ifndef DIC_G2P_SJIS_H
#define DIC_G2P_SJIS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t       *raw;
    uint32_t       n_words;
    uint32_t       n_kanji;
    const uint8_t *first_idx_raw;
    const uint8_t *word_offs_raw;
    const uint8_t *word_pool;
    const uint8_t *kanji_entries_raw;
    const uint8_t *kanji_pool;
    int            loaded;
} FastDic;

static FastDic g_dic;

static inline uint16_t dic_be16(const uint8_t *p) {
#ifdef __m68k__
    return *(const uint16_t *)p;
#else
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
#endif
}

static inline uint32_t dic_be32(const uint8_t *p) {
#ifdef __m68k__
    return *(const uint32_t *)p;
#else
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
#endif
}

static int dic_load(const char *path) {
    if (g_dic.loaded) return 1;
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 20 + 257 * 4) { fclose(fp); return 0; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(fp); return 0; }
    if ((long)fread(buf, 1, (size_t)sz, fp) != sz) { free(buf); fclose(fp); return 0; }
    fclose(fp);
    if (memcmp(buf, "KDIC", 4) != 0) { free(buf); return 0; }

    uint32_t n_words = dic_be32(buf + 4);
    uint32_t n_kanji = dic_be32(buf + 8);
    uint32_t wpool_sz = dic_be32(buf + 12);
    uint32_t kpool_sz = dic_be32(buf + 16);
    uint32_t off = 20;
    const uint8_t *first_idx_raw = buf + off; off += 257 * 4;
    const uint8_t *word_offs_raw = buf + off; off += n_words * 4;
    const uint8_t *word_pool     = buf + off; off += wpool_sz;
    const uint8_t *kanji_entries = buf + off; off += n_kanji * 4;
    const uint8_t *kanji_pool    = buf + off; off += kpool_sz;
    if ((long)off > sz) { free(buf); return 0; }

    g_dic.raw = buf;
    g_dic.n_words = n_words;
    g_dic.n_kanji = n_kanji;
    g_dic.first_idx_raw = first_idx_raw;
    g_dic.word_offs_raw = word_offs_raw;
    g_dic.word_pool = word_pool;
    g_dic.kanji_entries_raw = kanji_entries;
    g_dic.kanji_pool = kanji_pool;
    g_dic.loaded = 1;
    return 1;
}

static int dic_cmp_key(const uint8_t *rec, const uint8_t *s, int slen) {
    int klen = rec[0];
    int m = klen < slen ? klen : slen;
    int c = memcmp(rec + 1, s, (size_t)m);
    if (c != 0) return c;
    return klen - slen;
}

/* Binary search exact match of s[0..slen-1] in word_offs[lo..hi-1] */
static const uint8_t *dic_find_word(const uint8_t *s, int slen) {
    uint8_t b0 = s[0];
    int32_t lo = (int32_t)dic_be32(g_dic.first_idx_raw + (uint32_t)b0 * 4);
    int32_t hi = (int32_t)dic_be32(g_dic.first_idx_raw + (uint32_t)(b0 + 1) * 4) - 1;
    while (lo <= hi) {
        int32_t mid = (lo + hi) >> 1;
        uint32_t woff = dic_be32(g_dic.word_offs_raw + (uint32_t)mid * 4);
        const uint8_t *rec = g_dic.word_pool + woff;
        int c = dic_cmp_key(rec, s, slen);
        if (c == 0) return rec + 1 + rec[0]; /* points to [read_len][kana_ids...] */
        if (c < 0) lo = mid + 1;
        else       hi = mid - 1;
    }
    return NULL;
}

/* Binary search single kanji by 2-byte CP932 code */
static const uint8_t *dic_find_kanji(uint16_t sjis) {
    int32_t lo = 0, hi = (int32_t)g_dic.n_kanji - 1;
    while (lo <= hi) {
        int32_t mid = (lo + hi) >> 1;
        const uint8_t *ent = g_dic.kanji_entries_raw + (uint32_t)mid * 4;
        uint16_t key = dic_be16(ent);
        if (key == sjis) {
            uint16_t roff = dic_be16(ent + 2);
            return g_dic.kanji_pool + roff; /* points to [read_len][kana_ids...] */
        }
        if (key < sjis) lo = mid + 1;
        else            hi = mid - 1;
    }
    return NULL;
}

/* Append encoded kana_ids ([read_len][ids...]) as Shift-JIS Katakana to out[] */
static int dic_emit_kana_sjis(const uint8_t *rd, uint8_t *out, int pos, int max_out) {
    int n = rd[0], i;
    for (i = 0; i < n && pos < max_out - 3; i++) {
        uint8_t id = rd[1 + i];
        if (id == 91) {
            out[pos++] = 0x81; out[pos++] = 0x5B; /* ー */
        } else if (id >= 1 && id <= 86) {
            /* U+30A1..U+30F6 -> SJIS 0x8340..0x8396 (skipping 0x7F) */
            uint8_t idx = (uint8_t)(id - 1);
            out[pos++] = 0x83;
            out[pos++] = (uint8_t)(idx >= 0x3F ? (0x41 + idx) : (0x40 + idx));
        }
    }
    return pos;
}

static int dic_is_sjis_kanji(uint8_t c0, uint8_t c1) {
    if (c1 < 0x40 || c1 == 0x7F || c1 > 0xFC) return 0;
    return (c0 >= 0x88 && c0 <= 0x9F) || (c0 >= 0xE0 && c0 <= 0xFC);
}

/* Pre-resolve Shift-JIS kanji words via DIC.DAT into Katakana SJIS (leaves digits/counters/kana for awa-g2p) */
static void dic_preprocess_sjis(const char *in, char *out, int max_out) {
    const uint8_t *s = (const uint8_t *)in;
    int len = (int)strlen(in);
    int i = 0, pos = 0;
    int prev_was_digit = 0;

    while (i < len && pos < max_out - 4) {
        uint8_t c0 = s[i];
        if (c0 < 0x80) {
            out[pos++] = (char)c0;
            prev_was_digit = (c0 >= '0' && c0 <= '9');
            i++;
            continue;
        }
        /* If UTF-8 3-byte sequence (e.g. host test), copy verbatim for awa-g2p */
        if ((c0 & 0xF0) == 0xE0 && i + 2 < len && (s[i + 1] & 0xC0) == 0x80 && (s[i + 2] & 0xC0) == 0x80) {
            out[pos++] = (char)s[i++];
            out[pos++] = (char)s[i++];
            out[pos++] = (char)s[i++];
            prev_was_digit = 0;
            continue;
        }
        if (i + 1 >= len) break;
        uint8_t c1 = s[i + 1];

        /* Common counter kanji right after digits (e.g. 2026年 -> ネン, 3時 -> ジ) */
        if (dic_is_sjis_kanji(c0, c1) && prev_was_digit) {
            static const struct { uint16_t sjis; uint8_t rd[4]; } COUNTERS[] = {
                { 0x944E, {2, 45, 83} },     /* 年 -> ネン */
                { 0x8C8E, {2, 12, 36} },     /* 月 -> ガツ */
                { 0x93FA, {2, 43, 33} },     /* 日 -> ニチ */
                { 0x8E9E, {1, 24} },         /* 時 -> ジ */
                { 0x95AA, {2, 53, 83} },     /* 分 -> フン */
                { 0x9562, {3, 51, 71, 6} },  /* 秒 -> ビョウ */
                { 0x897E, {2, 8, 83} },      /* 円 -> エン */
                { 0x906C, {2, 43, 83} },     /* 人 -> ニン */
                { 0x89F1, {2, 11, 4} },      /* 回 -> カイ */
                { 0x8CC2, {1, 19} },         /* 個 -> コ */
                { 0x9687, {2, 62, 4} },      /* 枚 -> マイ */
                { 0x967B, {2, 59, 83} },     /* 本 -> ホン */
                { 0x8DD0, {2, 21, 4} },      /* 歳 -> サイ */
                { 0x94D4, {2, 48, 83} },     /* 番 -> バン */
            };
            uint16_t code = (uint16_t)(((uint16_t)c0 << 8) | c1);
            int ci;
            for (ci = 0; ci < (int)(sizeof(COUNTERS) / sizeof(COUNTERS[0])); ci++) {
                if (COUNTERS[ci].sjis == code) {
                    pos = dic_emit_kana_sjis(COUNTERS[ci].rd, (uint8_t *)out, pos, max_out);
                    i += 2;
                    prev_was_digit = 0;
                    break;
                }
            }
            if (ci < (int)(sizeof(COUNTERS) / sizeof(COUNTERS[0]))) continue;
        }

        if (dic_is_sjis_kanji(c0, c1) && !prev_was_digit) {
            int rem = len - i;
            int max_l = rem < 12 ? rem : 12;
            const uint8_t *rd = NULL;
            int match_l = 0, try_l;
            for (try_l = max_l; try_l >= 4; try_l--) {
                rd = dic_find_word(s + i, try_l);
                if (rd) { match_l = try_l; break; }
            }
            if (rd) {
                pos = dic_emit_kana_sjis(rd, (uint8_t *)out, pos, max_out);
                i += match_l;
                prev_was_digit = 0;
                continue;
            }
            uint16_t code = (uint16_t)(((uint16_t)c0 << 8) | c1);
            rd = dic_find_kanji(code);
            if (rd) {
                pos = dic_emit_kana_sjis(rd, (uint8_t *)out, pos, max_out);
                i += 2;
                prev_was_digit = 0;
                continue;
            }
        }
        prev_was_digit = (c0 == 0x82 && c1 >= 0x4F && c1 <= 0x58);
        out[pos++] = (char)c0;
        out[pos++] = (char)c1;
        i += 2;
    }
    out[pos] = '\0';
}

#endif /* DIC_G2P_SJIS_H */
