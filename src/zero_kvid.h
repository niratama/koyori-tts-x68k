/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * zero_kvid.h - Fast MC68000 byte-aligned delta-RLE video decoder (KVID v1)
 * Renders 16-color (4bpp) or 256-color (8bpp) anti-aliased video directly to
 * X68000 GVRAM (0xC00000) while Human68k TVRAM overlays 3-color karaoke lyrics.
 */
#ifndef ZERO_KVID_H
#define ZERO_KVID_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __m68k__
#include <x68k/iocs.h>
#endif

#define KVID_MAX_LAGS 256

typedef struct {
    uint32_t start_cs;
    uint32_t end_cs;
    uint16_t max_lag_cs;
    uint32_t frame;
} KvidLagEvent;

typedef struct {
    FILE    *fp;
    uint8_t  bpp;
    uint16_t width;
    uint16_t height;
    uint16_t x_off;
    uint16_t y_off;
    uint16_t fps_q8;
    uint32_t n_frames;
    uint32_t cur_frame;
    uint32_t max_frame_bytes;
    uint32_t data_start_off;
    uint8_t *fbuf;
    int      prev_crt_mode;
    int      prev_tpal[4];
    int      is_256_mode;
    int      draw_x;
    int      draw_y;
    int      active;
    uint32_t decode_cs_total;
    uint32_t read_cs_total;
    uint32_t frames_drawn;
    const uint8_t *dec_src;
    uint16_t *dec_p;
    uint16_t *dec_line;
    int      decoding;
    int      slice_bytes;
    uint16_t read_need;
    uint16_t read_got;
    uint8_t  skip_next_tick;
    KvidLagEvent lags[KVID_MAX_LAGS];
    int      lag_count;
    int      lag_total;
    int      lag_in_burst;
    int      lag_max_cs;
} KvidPlayer;

static KvidPlayer g_kvid;
static const char *z_kvid_path = NULL;
static const char *z_kvid_laglog_path = NULL;
static int z_kvid_disabled = 0;

static inline uint16_t kvid_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t kvid_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Clear TVRAM Planes 0, 1 (text) and 2 (backdrop mask) on 1-indexed text row `row1` (~0.2ms!) */
static void kvid_tbox_clear_row(int row1) {
#ifdef __m68k__
    if (!g_kvid.active || row1 < 1 || row1 > 32) return;
    int ssp = _iocs_b_super(0);
    uint32_t off = (uint32_t)(row1 - 1) * 2048UL;
    uint8_t *p0 = (uint8_t *)(0xE00000UL + off);
    uint8_t *p1 = (uint8_t *)(0xE20000UL + off);
    uint8_t *p2 = (uint8_t *)(0xE40000UL + off);
    int cols = g_kvid.is_256_mode ? 32 : 64;
    int y;
    for (y = 0; y < 16; y++) {
        memset(p0, 0, (size_t)cols);
        memset(p1, 0, (size_t)cols);
        memset(p2, 0, (size_t)cols);
        p0 += 128; p1 += 128; p2 += 128;
    }
    _iocs_b_super(ssp);
#else
    (void)row1;
#endif
}

/* Draw tight opaque-black backdrop on TVRAM Plane 2 ONLY behind columns [col0..col0+ncols-1] */
static void kvid_tbox_set(int row1, int col0, int ncols) {
#ifdef __m68k__
    if (!g_kvid.active || row1 < 1 || row1 > 32) return;
    int max_cols = g_kvid.is_256_mode ? 32 : 64;
    if (col0 < 0) { ncols += col0; col0 = 0; }
    if (col0 + ncols > max_cols) ncols = max_cols - col0;
    if (ncols <= 0) { kvid_tbox_clear_row(row1); return; }
    int ssp = _iocs_b_super(0);
    uint32_t off = (uint32_t)(row1 - 1) * 2048UL;
    uint8_t *p0 = (uint8_t *)(0xE00000UL + off);
    uint8_t *p1 = (uint8_t *)(0xE20000UL + off);
    uint8_t *p2 = (uint8_t *)(0xE40000UL + off);
    int y;
    for (y = 0; y < 16; y++) {
        memset(p0, 0, (size_t)max_cols);
        memset(p1, 0, (size_t)max_cols);
        memset(p2, 0, (size_t)max_cols);
        memset(p2 + col0, 0xFF, (size_t)ncols);
        p0 += 128; p1 += 128; p2 += 128;
    }
    _iocs_b_super(ssp);
#else
    (void)row1; (void)col0; (void)ncols;
#endif
}

/* Direct IOCS text blit to TVRAM (bypasses Human68k CON/ANSI overhead completely!) */
static void kvid_put_text(int attr, int col0, int row1, const char *s, int len) {
#ifdef __m68k__
    if (!g_kvid.active || len <= 0 || row1 < 1 || row1 > 32) return;
    int max_cols = g_kvid.is_256_mode ? 32 : 64;
    if (col0 < 0 || col0 >= max_cols) return;
    if (col0 + len > max_cols) len = max_cols - col0;
    if (len <= 0) return;
    _iocs_b_putmes(attr, col0, row1 - 1, len - 1, s);
#else
    (void)attr; (void)col0; (void)row1; (void)s; (void)len;
#endif
}

static void kvid_close(void) {
    if (g_kvid.fp) {
        fclose(g_kvid.fp);
        g_kvid.fp = NULL;
    }
    if (g_kvid.fbuf) {
        free(g_kvid.fbuf);
        g_kvid.fbuf = NULL;
    }
#ifdef __m68k__
    if (g_kvid.active) {
        int r, i;
        for (r = 1; r <= 32; r++) kvid_tbox_clear_row(r);
        {
            int ssp = _iocs_b_super(0);
            volatile uint16_t *tpal = (volatile uint16_t *)0xE82200UL;
            for (i = 0; i < 4; i++) {
                if (g_kvid.prev_tpal[i] >= 0) tpal[4 + i] = (uint16_t)g_kvid.prev_tpal[i];
            }
            _iocs_b_super(ssp);
        }
        printf("\033[>5l"); /* restore text cursor */
        fflush(stdout);
        if (g_kvid.prev_crt_mode >= 0) {
            _iocs_crtmod(g_kvid.prev_crt_mode);
        }
    }
#endif
    g_kvid.active = 0;
}

static int kvid_open(const char *path) {
    memset(&g_kvid, 0, sizeof(g_kvid));
    g_kvid.prev_crt_mode = -1;

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        printf("Error: failed to open KVID video %s\n", path);
        return 0;
    }
    uint8_t hdr[32];
    if (fread(hdr, 1, 32, fp) != 32 || memcmp(hdr, "KVID", 4) != 0 || hdr[4] != 1) {
        printf("Error: invalid KVID header in %s\n", path);
        fclose(fp);
        return 0;
    }
    g_kvid.bpp             = hdr[5];
    g_kvid.width           = kvid_be16(hdr + 6);
    g_kvid.height          = kvid_be16(hdr + 8);
    g_kvid.x_off           = kvid_be16(hdr + 10);
    g_kvid.y_off           = kvid_be16(hdr + 12);
    g_kvid.fps_q8          = kvid_be16(hdr + 14);
    g_kvid.n_frames        = kvid_be32(hdr + 16);
    g_kvid.max_frame_bytes = kvid_be32(hdr + 20);
    if (g_kvid.max_frame_bytes < 16 || g_kvid.max_frame_bytes > 65536 || g_kvid.fps_q8 == 0) {
        printf("Error: unsupported KVID parameters\n");
        fclose(fp);
        return 0;
    }

    int n_pal = (g_kvid.bpp <= 4) ? 16 : 256;
    uint8_t pal_raw[512];
    if (fread(pal_raw, 1, (size_t)(n_pal * 2), fp) != (size_t)(n_pal * 2)) {
        fclose(fp);
        return 0;
    }

    g_kvid.fbuf = (uint8_t *)malloc(g_kvid.max_frame_bytes + 4);
    if (!g_kvid.fbuf) {
        printf("Error: out of memory for KVID frame buffer (%lu B)\n", (unsigned long)g_kvid.max_frame_bytes);
        fclose(fp);
        return 0;
    }

    g_kvid.fp = fp;
    g_kvid.data_start_off = (uint32_t)(32 + n_pal * 2);
    g_kvid.cur_frame = 0;
    /* Weighted pixel-cycle budget per 10ms tick (~2500 units = ~3-3.5ms on 10MHz 68000!) */
    g_kvid.slice_bytes = 2500;

#ifdef __m68k__
    g_kvid.prev_crt_mode = _iocs_crtmod(-1);
    if (g_kvid.width <= 256 && g_kvid.height <= 256) {
        g_kvid.is_256_mode = 1;
        g_kvid.draw_x = (256 - (int)g_kvid.width) / 2;
        g_kvid.draw_y = (256 - (int)g_kvid.height) / 2;
        _iocs_crtmod((g_kvid.bpp <= 4) ? 6 : 10); /* 6=256x256 16col, 10=256x256 256col */
    } else {
        g_kvid.is_256_mode = 0;
        g_kvid.draw_x = (int)g_kvid.x_off;
        g_kvid.draw_y = (int)g_kvid.y_off;
        _iocs_crtmod((g_kvid.bpp <= 4) ? 4 : 8);  /* 4=512x512 16col, 8=512x512 256col */
    }
    _iocs_g_clr_on();
    _iocs_vpage(1);
    int i;
    for (i = 0; i < n_pal; i++) {
        _iocs_gpalet(i, (int)kvid_be16(pal_raw + i * 2));
    }
    /* Configure TVRAM Plane 2 as opaque black text-backdrop layer directly via Text Palette RAM:
       color 4 = opaque black (0x0001), 5/6/7 = individual Cyan/Yellow/White copies of 1/2/3 */
    {
        int ssp = _iocs_b_super(0);
        volatile uint16_t *tpal = (volatile uint16_t *)0xE82200UL;
        for (i = 0; i < 4; i++) g_kvid.prev_tpal[i] = (int)tpal[4 + i];
        tpal[4] = 0x0001;  /* opaque pure black (I=1 avoids VICON 0x0000 transparency) */
        tpal[5] = tpal[1]; /* Cyan on black box */
        tpal[6] = tpal[2]; /* Yellow on black box */
        tpal[7] = tpal[3]; /* White on black box */
        _iocs_b_super(ssp);
    }
    /* Clear text, hide blinking cursor, clear Plane 2 mask */
    printf("\033[2J\033[>5h");
    fflush(stdout);
    g_kvid.active = 1;
    for (i = 1; i <= 32; i++) kvid_tbox_clear_row(i);
#else
    g_kvid.active = 1;
#endif
    return 1;
}

/* Decode up to `max_budget` weighted pixel-work units into X68000 GVRAM (0 = full frame).
   RUN subtracts n, LITERAL subtracts 2*n, SKIP/NEXT subtracts 4 -> guaranteed <=4ms per 10ms tick! */
static int kvid_decode_slice(int max_budget) {
#ifdef __m68k__
    int ssp = _iocs_b_super(0);
    const uint8_t *a0_src = g_kvid.dec_src;
    uint16_t *a1_p = g_kvid.dec_p;
    uint16_t *a2_line = g_kvid.dec_line;
    int32_t d3_bud = (max_budget > 0) ? max_budget : 0x7FFFFFFFL;
    uint32_t d0, d1, d2;
    int done = 0;

    __asm__ volatile (
        "1:\n\t"                        /* .kvid_loop */
        "tst.l %3\n\t"
        "ble.s 8f\n\t"                  /* work budget reached -> yield cleanly to 10ms audio tick! */
        "moveq #0, %4\n\t"
        "move.b (%0)+, %4\n\t"
        "bmi.s 3f\n\t"                  /* 0x80..0xFF -> draw */
        "beq.s 7f\n\t"                  /* 0x00 -> END_FRAME */
        "cmpi.b #0x40, %4\n\t"
        "bcc.s 2f\n\t"                  /* 0x40..0x7F -> SKIP_PX */
        /* NEXT_LINES (1..63): a2 += op * 1024 */
        "subq.l #4, %3\n\t"
        "lsl.l #8, %4\n\t"
        "add.l %4, %4\n\t"
        "add.l %4, %4\n\t"
        "adda.l %4, %2\n\t"
        "movea.l %2, %1\n\t"
        "bra.s 1b\n\t"
        "2:\n\t"                        /* SKIP_PX (0x40..0x7F) */
        "subq.l #4, %3\n\t"
        "subi.w #0x3F, %4\n\t"
        "add.w %4, %4\n\t"
        "adda.w %4, %1\n\t"
        "bra.s 1b\n\t"
        "3:\n\t"                        /* draw: RUN or LITERAL */
        "cmpi.b #0xC0, %4\n\t"
        "bcc.s 5f\n\t"                  /* 0xC0..0xFF -> LITERAL */
        /* RUN (0x80..0xBF): n = op - 0x7F (1..64), budget -= n */
        "subi.w #0x7F, %4\n\t"
        "sub.l %4, %3\n\t"
        "moveq #0, %5\n\t"
        "move.b (%0)+, %5\n\t"
        "move.w %5, %6\n\t"
        "swap %5\n\t"
        "move.w %6, %5\n\t"
        "lsr.w #1, %4\n\t"
        "bcc.s 4f\n\t"
        "move.w %5, (%1)+\n\t"
        "4:\n\t"
        "subq.w #1, %4\n\t"
        "bmi.s 1b\n\t"
        "41:\n\t"
        "move.l %5, (%1)+\n\t"
        "dbra %4, 41b\n\t"
        "bra.s 1b\n\t"
        "5:\n\t"                        /* LITERAL (0xC0..0xFF): n = op - 0xBF, budget -= 2*n */
        "subi.w #0xBF, %4\n\t"
        "sub.l %4, %3\n\t"
        "sub.l %4, %3\n\t"
        "subq.w #1, %4\n\t"             /* 0..63 for dbra */
        "moveq #0, %5\n\t"
        "6:\n\t"
        "move.b (%0)+, %5\n\t"
        "move.w %5, (%1)+\n\t"
        "dbra %4, 6b\n\t"
        "bra.s 1b\n\t"
        "7:\n\t"                        /* END_FRAME */
        "moveq #1, %7\n\t"
        "8:\n\t"                        /* YIELD / EXIT */
        : "+a"(a0_src), "+a"(a1_p), "+a"(a2_line), "+d"(d3_bud),
          "=&d"(d0), "=&d"(d1), "=&d"(d2), "+d"(done)
        :
        : "memory", "cc"
    );
    _iocs_b_super(ssp);
    g_kvid.dec_src = a0_src;
    g_kvid.dec_p = a1_p;
    g_kvid.dec_line = a2_line;
    if (done) g_kvid.decoding = 0;
    return done;
#else
    (void)max_budget;
    g_kvid.decoding = 0;
    return 1;
#endif
}

/* Begin reading the next KVID frame (chunked up to 4 KB per 10ms tick in cooperative mode) */
static int kvid_read_chunk(int max_chunk) {
    if (!g_kvid.active || !g_kvid.fp) return 0;
#ifdef __m68k__
    int t0 = _iocs_ontime().sec;
#endif
    if (g_kvid.read_need == 0) {
        if (g_kvid.cur_frame >= g_kvid.n_frames) return 0;
        uint8_t fhdr[4];
        if (fread(fhdr, 1, 4, g_kvid.fp) != 4) return 0;
        uint16_t psz = kvid_be16(fhdr + 2);
        if (psz > g_kvid.max_frame_bytes) return 0;
        g_kvid.read_need = psz;
        g_kvid.read_got = 0;
    }
    uint16_t rem = (uint16_t)(g_kvid.read_need - g_kvid.read_got);
    uint16_t want = (max_chunk > 0 && rem > (uint16_t)max_chunk) ? (uint16_t)max_chunk : rem;
    if (want > 0) {
        if (fread(g_kvid.fbuf + g_kvid.read_got, 1, want, g_kvid.fp) != want) {
            g_kvid.read_need = 0;
            return 0;
        }
        g_kvid.read_got = (uint16_t)(g_kvid.read_got + want);
    }
#ifdef __m68k__
    int t1 = _iocs_ontime().sec;
    int dt_r = t1 - t0;
    if (dt_r < 0) dt_r += 8640000;
    g_kvid.read_cs_total += (uint32_t)dt_r;
#endif
    if (g_kvid.read_got >= g_kvid.read_need) {
        g_kvid.read_need = 0;
        g_kvid.read_got = 0;
        uint16_t *base = (uint16_t *)(0xC00000UL + ((uint32_t)g_kvid.draw_y << 10) + ((uint32_t)g_kvid.draw_x << 1));
        g_kvid.dec_src = g_kvid.fbuf;
        g_kvid.dec_p = base;
        g_kvid.dec_line = base;
        g_kvid.decoding = 1;
        g_kvid.cur_frame++;
        return 1;
    }
    return 1; /* still reading remaining chunks on next 10ms tick */
}

/* Read and draw one complete frame (used by standalone benchmark mode) */
static int kvid_step_frame(void) {
    if (!kvid_read_chunk(0)) return 0;
#ifdef __m68k__
    int t1 = _iocs_ontime().sec;
#endif
    kvid_decode_slice(0);
#ifdef __m68k__
    int t2 = _iocs_ontime().sec;
    int dt_d = t2 - t1;
    if (dt_d < 0) dt_d += 8640000;
    g_kvid.decode_cs_total += (uint32_t)dt_d;
#endif
    g_kvid.frames_drawn++;
    return 1;
}

/* Called from 10ms singing tick: chunked <=4KB fread ticks and <=2500-unit decode slices */
static void kvid_poll_sync(uint32_t elapsed_cs) {
    if (!g_kvid.active) return;
    if (g_kvid.skip_next_tick) {
        g_kvid.skip_next_tick = 0;
        return;
    }
    if (g_kvid.decoding) {
#ifdef __m68k__
        int t1 = _iocs_ontime().sec;
#endif
        if (kvid_decode_slice(g_kvid.slice_bytes)) g_kvid.frames_drawn++;
#ifdef __m68k__
        int t2 = _iocs_ontime().sec;
        int dt_d = t2 - t1;
        if (dt_d < 0) dt_d += 8640000;
        g_kvid.decode_cs_total += (uint32_t)dt_d;
#endif
        return;
    }
    if (g_kvid.read_need > 0) {
        kvid_read_chunk(4096);
        return;
    }
    if (g_kvid.cur_frame >= g_kvid.n_frames) return;
    /* target frame = elapsed_cs * fps_q8 / 25600 (32-bit safe up to >1 hour @ 30fps) */
    uint32_t target = (elapsed_cs * (uint32_t)g_kvid.fps_q8) / 25600UL;
    if (target >= g_kvid.cur_frame) {
        /* Read first <=4KB chunk on this tick; remaining chunks & decode run on subsequent ticks */
        kvid_read_chunk(4096);
    }
}

/* Record real-time lag burst (>20ms behind target 10ms tick) */
static void kvid_lag_record(uint32_t elapsed_cs, int lag_cs) {
    if (lag_cs > 2) {
        if (lag_cs > g_kvid.lag_max_cs) g_kvid.lag_max_cs = lag_cs;
        if (!g_kvid.lag_in_burst) {
            g_kvid.lag_total++;
            if (g_kvid.lag_count < KVID_MAX_LAGS) {
                KvidLagEvent *e = &g_kvid.lags[g_kvid.lag_count++];
                e->start_cs = elapsed_cs;
                e->end_cs = elapsed_cs;
                e->max_lag_cs = (uint16_t)lag_cs;
                e->frame = g_kvid.cur_frame;
                g_kvid.lag_in_burst = 1;
            } else {
                g_kvid.lag_in_burst = 2; /* overflowed display table */
            }
        } else if (g_kvid.lag_in_burst == 1 && g_kvid.lag_count > 0) {
            KvidLagEvent *e = &g_kvid.lags[g_kvid.lag_count - 1];
            e->end_cs = elapsed_cs;
            if ((uint16_t)lag_cs > e->max_lag_cs) e->max_lag_cs = (uint16_t)lag_cs;
        }
    } else {
        g_kvid.lag_in_burst = 0;
    }
}

static void kvid_print_lag_report(void) {
    if (g_kvid.lag_total == 0) {
        printf("Lag (>20ms): 0 bursts (100%% real-time!)\n");
    } else {
        int show = (g_kvid.lag_count < 10) ? g_kvid.lag_count : 10;
        printf("Lag (>20ms): %d burst%s (max +%dms%s)\n",
               g_kvid.lag_total, (g_kvid.lag_total == 1) ? "" : "s",
               g_kvid.lag_max_cs * 10,
               (g_kvid.lag_total > show) ? ", showing first 10" : "");
        int i;
        for (i = 0; i < show; i++) {
            KvidLagEvent *e = &g_kvid.lags[i];
            uint32_t s0 = e->start_cs / 100, c0 = e->start_cs % 100;
            uint32_t s1 = e->end_cs / 100,   c1 = e->end_cs % 100;
            printf("  #%02d %lu:%02lu.%02lu - %lu:%02lu.%02lu  max +%ums  (frame %lu)\n",
                   i + 1,
                   (unsigned long)(s0 / 60), (unsigned long)(s0 % 60), (unsigned long)c0,
                   (unsigned long)(s1 / 60), (unsigned long)(s1 % 60), (unsigned long)c1,
                   (unsigned)(e->max_lag_cs * 10), (unsigned long)e->frame);
        }
    }
    if (z_kvid_laglog_path) {
        FILE *fp = fopen(z_kvid_laglog_path, "w");
        if (fp) {
            fprintf(fp, "KVID: %lu frames (%ux%u, %ubpp), Read %lu.%02lus, Decode+GVRAM %lu.%02lus (%lu ms/f)\n",
                    (unsigned long)g_kvid.frames_drawn,
                    (unsigned)g_kvid.width, (unsigned)g_kvid.height, (unsigned)g_kvid.bpp,
                    (unsigned long)(g_kvid.read_cs_total / 100), (unsigned long)(g_kvid.read_cs_total % 100),
                    (unsigned long)(g_kvid.decode_cs_total / 100), (unsigned long)(g_kvid.decode_cs_total % 100),
                    g_kvid.frames_drawn ? (unsigned long)((g_kvid.decode_cs_total * 10) / g_kvid.frames_drawn) : 0UL);
            fprintf(fp, "Lag (>20ms): %d bursts (max +%dms, logged %d)\n",
                    g_kvid.lag_total, g_kvid.lag_max_cs * 10, g_kvid.lag_count);
            int i;
            for (i = 0; i < g_kvid.lag_count; i++) {
                KvidLagEvent *e = &g_kvid.lags[i];
                uint32_t s0 = e->start_cs / 100, c0 = e->start_cs % 100;
                uint32_t s1 = e->end_cs / 100,   c1 = e->end_cs % 100;
                fprintf(fp, "  #%03d %lu:%02lu.%02lu - %lu:%02lu.%02lu  max +%ums  (frame %lu)\n",
                        i + 1,
                        (unsigned long)(s0 / 60), (unsigned long)(s0 % 60), (unsigned long)c0,
                        (unsigned long)(s1 / 60), (unsigned long)(s1 % 60), (unsigned long)c1,
                        (unsigned)(e->max_lag_cs * 10), (unsigned long)e->frame);
            }
            fclose(fp);
            printf("Saved lag profile to %s\n", z_kvid_laglog_path);
        }
    }
}

/* Standalone KVID playback & benchmark */
static int kvid_play_standalone(const char *path) {
    if (!kvid_open(path)) return 1;
#ifdef __m68k__
    int start_cs = _iocs_ontime().sec;
    uint32_t f;
    for (f = 0; f < g_kvid.n_frames; f++) {
        uint32_t due_cs = (f * 25600UL) / (uint32_t)g_kvid.fps_q8;
        for (;;) {
            int now = _iocs_ontime().sec;
            int el = now - start_cs;
            if (el < 0) el += 8640000;
            if ((uint32_t)el >= due_cs) break;
        }
        if (!kvid_step_frame()) break;
    }
    int end_cs = _iocs_ontime().sec;
    int total_cs = end_cs - start_cs;
    if (total_cs < 0) total_cs += 8640000;
    uint32_t frames = g_kvid.frames_drawn;
    uint32_t dec_cs = g_kvid.decode_cs_total;
    uint32_t rd_cs  = g_kvid.read_cs_total;
    uint16_t w = g_kvid.width, h = g_kvid.height;
    uint8_t bpp = g_kvid.bpp;
    kvid_close();
    printf("KVID Played %lu frames (%ux%u, %ubpp) in %d.%02ds\n",
           (unsigned long)frames, (unsigned)w, (unsigned)h, (unsigned)bpp,
           total_cs / 100, total_cs % 100);
    if (frames > 0) {
        printf("  Read: %lu.%02lus (%lu ms/f), Decode+GVRAM: %lu.%02lus (%lu ms/f)\n",
               (unsigned long)(rd_cs / 100), (unsigned long)(rd_cs % 100),
               (unsigned long)((rd_cs * 10) / frames),
               (unsigned long)(dec_cs / 100), (unsigned long)(dec_cs % 100),
               (unsigned long)((dec_cs * 10) / frames));
    }
#else
    kvid_close();
#endif
    return 0;
}

#endif /* ZERO_KVID_H */
