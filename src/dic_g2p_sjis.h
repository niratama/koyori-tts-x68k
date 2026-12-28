/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * dic_g2p_sjis.h - Zero-malloc on-disk cached binary-search Shift-JIS dictionary (DIC.DAT)
 * Built from SudachiDict (Apache License 2.0) in MC68000 Big-Endian native format.
 *
 * Uses only ~3 KB of static RAM (1 KB first-byte bucket index + 2 x 1 KB sector cache)
 * and reads only a few KB per sentence via fseek/fread, making it fast even on real
 * X68000 5.25" 2HD FDDs while supporting any DIC.DAT size (~120 KB compact or ~330 KB full).
 */
#ifndef DIC_G2P_SJIS_H
#define DIC_G2P_SJIS_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define DIC_CACHE_SZ 1024

typedef struct {
    FILE    *fp;
    uint32_t n_words;
    uint32_t n_kanji;
    uint32_t off_word_offs;
    uint32_t off_word_pool;
    uint32_t off_kanji_ent;
    uint32_t off_kanji_pool;
    uint32_t file_sz;
    uint32_t first_idx[257];          /* 1,028 B in RAM */
    uint8_t  cbuf[2][DIC_CACHE_SZ];   /* 2,048 B sector cache (slot 0: index, slot 1: pool) */
    uint32_t cbase[2];
    uint32_t clen[2];
    uint32_t disk_reads;
    int      loaded;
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

/* Read len bytes at file offset off using 1 KB cache slot (0=index, 1=pool) */
static int dic_read_cached(int slot, uint32_t off, uint8_t *dst, uint32_t len) {
    if (off + len > g_dic.file_sz) return 0;
    if (off >= g_dic.cbase[slot] && (off + len) <= (g_dic.cbase[slot] + g_dic.clen[slot])) {
        memcpy(dst, g_dic.cbuf[slot] + (off - g_dic.cbase[slot]), (size_t)len);
        return 1;
    }
    /* Align cache base to 512-byte boundary (FDD/HDD sector friendly) unless len crosses it */
    uint32_t base = off & ~511UL;
    if ((off + len) > (base + DIC_CACHE_SZ)) base = off;
    uint32_t to_read = g_dic.file_sz - base;
    if (to_read > DIC_CACHE_SZ) to_read = DIC_CACHE_SZ;
    if (fseek(g_dic.fp, (long)base, SEEK_SET) != 0) return 0;
    uint32_t got = (uint32_t)fread(g_dic.cbuf[slot], 1, (size_t)to_read, g_dic.fp);
    g_dic.cbase[slot] = base;
    g_dic.clen[slot] = got;
    g_dic.disk_reads++;
    if ((off - base) + len > got) return 0;
    memcpy(dst, g_dic.cbuf[slot] + (off - base), (size_t)len);
    return 1;
}

static int dic_load(const char *path) {
    if (g_dic.loaded) return 1;
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 20 + 257 * 4) { fclose(fp); return 0; }

    uint8_t hdr[20];
    if (fread(hdr, 1, 20, fp) != 20 || memcmp(hdr, "KDIC", 4) != 0) {
        fclose(fp);
        return 0;
    }
    uint32_t n_words  = dic_be32(hdr + 4);
    uint32_t n_kanji  = dic_be32(hdr + 8);
    uint32_t wpool_sz = dic_be32(hdr + 12);
    uint32_t kpool_sz = dic_be32(hdr + 16);

    uint8_t fraw[257 * 4];
    if (fread(fraw, 1, sizeof(fraw), fp) != sizeof(fraw)) {
        fclose(fp);
        return 0;
    }
    int i;
    for (i = 0; i < 257; i++) g_dic.first_idx[i] = dic_be32(fraw + i * 4);

    uint32_t off = 20 + 257 * 4;
    g_dic.off_word_offs  = off; off += n_words * 4;
    g_dic.off_word_pool  = off; off += wpool_sz;
    g_dic.off_kanji_ent  = off; off += n_kanji * 4;
    g_dic.off_kanji_pool = off; off += kpool_sz;
    if ((long)off > sz) { fclose(fp); return 0; }

    g_dic.fp = fp;
    g_dic.n_words = n_words;
    g_dic.n_kanji = n_kanji;
    g_dic.file_sz = (uint32_t)sz;
    g_dic.cbase[0] = g_dic.cbase[1] = 0;
    g_dic.clen[0]  = g_dic.clen[1]  = 0;
    g_dic.disk_reads = 0;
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

/* On-disk binary search for exact match of s[0..slen-1]; writes [read_len][kana_ids...] to rd_out */
static int dic_find_word(const uint8_t *s, int slen, uint8_t *rd_out) {
    uint8_t b0 = s[0];
    int32_t lo = (int32_t)g_dic.first_idx[b0];
    int32_t hi = (int32_t)g_dic.first_idx[b0 + 1] - 1;
    uint8_t obuf[4], rec[48];

    while (lo <= hi) {
        int32_t mid = (lo + hi) >> 1;
        if (!dic_read_cached(0, g_dic.off_word_offs + (uint32_t)mid * 4, obuf, 4)) return 0;
        uint32_t woff = dic_be32(obuf);
        uint32_t pool_abs = g_dic.off_word_pool + woff;
        uint32_t avail = g_dic.file_sz - pool_abs;
        uint32_t rlen = avail < 46 ? avail : 46;
        if (!dic_read_cached(1, pool_abs, rec, rlen)) return 0;
        int c = dic_cmp_key(rec, s, slen);
        if (c == 0) {
            int klen = rec[0];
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

/* On-disk binary search for single kanji by 2-byte CP932 code */
static int dic_find_kanji(uint16_t sjis, uint8_t *rd_out) {
    int32_t lo = 0, hi = (int32_t)g_dic.n_kanji - 1;
    uint8_t ent[4], krec[32];

    while (lo <= hi) {
        int32_t mid = (lo + hi) >> 1;
        if (!dic_read_cached(0, g_dic.off_kanji_ent + (uint32_t)mid * 4, ent, 4)) return 0;
        uint16_t key = dic_be16(ent);
        if (key == sjis) {
            uint16_t roff = dic_be16(ent + 2);
            uint32_t pool_abs = g_dic.off_kanji_pool + roff;
            uint32_t avail = g_dic.file_sz - pool_abs;
            uint32_t rlen = avail < 32 ? avail : 32;
            if (!dic_read_cached(1, pool_abs, krec, rlen)) return 0;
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

/* Append encoded kana_ids ([read_len][ids...]) as Shift-JIS Katakana to out[] */
static int dic_emit_kana_sjis(const uint8_t *rd, uint8_t *out, int pos, int max_out) {
    int n = rd[0], i;
    for (i = 0; i < n && pos < max_out - 3; i++) {
        uint8_t id = rd[1 + i];
        if (id == 91) {
            out[pos++] = 0x81; out[pos++] = 0x5B; /* ー */
        } else if (id >= 1 && id <= 86) {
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

/* Pre-resolve Shift-JIS kanji words via on-disk DIC.DAT; returns count of kanji replacements */
static int dic_preprocess_sjis(const char *in, char *out, int max_out) {
    const uint8_t *s = (const uint8_t *)in;
    int len = (int)strlen(in);
    int i = 0, pos = 0, replaced = 0;
    int prev_was_digit = 0;
    uint8_t rd[36];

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
                    replaced++;
                    prev_was_digit = 0;
                    break;
                }
            }
            if (ci < (int)(sizeof(COUNTERS) / sizeof(COUNTERS[0]))) continue;
        }

        if (dic_is_sjis_kanji(c0, c1) && !prev_was_digit) {
            /* Collect valid Shift-JIS character boundary lengths in [4..12] (avoids mid-char seeks!) */
            int lens[6], nl = 0, p = i;
            while (p < len && (p - i) < 12 && nl < 6) {
                uint8_t b = s[p];
                p += (b < 0x80 || (b >= 0xA1 && b <= 0xDF)) ? 1 : 2;
                if (p <= len && (p - i) >= 4) lens[nl++] = p - i;
            }
            int match_l = 0, li;
            for (li = nl - 1; li >= 0; li--) {
                if (dic_find_word(s + i, lens[li], rd)) {
                    match_l = lens[li];
                    break;
                }
            }
            if (match_l > 0) {
                pos = dic_emit_kana_sjis(rd, (uint8_t *)out, pos, max_out);
                i += match_l;
                replaced++;
                prev_was_digit = 0;
                continue;
            }
            uint16_t code = (uint16_t)(((uint16_t)c0 << 8) | c1);
            if (dic_find_kanji(code, rd)) {
                pos = dic_emit_kana_sjis(rd, (uint8_t *)out, pos, max_out);
                i += 2;
                replaced++;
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
    return replaced;
}

#endif /* DIC_G2P_SJIS_H */
