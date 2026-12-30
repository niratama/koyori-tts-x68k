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
} KvidPlayer;

static KvidPlayer g_kvid;
static const char *z_kvid_path = NULL;
static int z_kvid_disabled = 0;

static inline uint16_t kvid_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t kvid_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Clear TVRAM Plane 2 (0xE40000) mask on 1-indexed text row `row1` (16 scanlines) */
static void kvid_tbox_clear_row(int row1) {
#ifdef __m68k__
    if (!g_kvid.active || row1 < 1 || row1 > 32) return;
    int ssp = _iocs_b_super(0);
    uint8_t *p = (uint8_t *)(0xE40000UL + (uint32_t)(row1 - 1) * 2048UL);
    int y;
    for (y = 0; y < 16; y++) {
        memset(p, 0, 64);
        p += 128;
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
    uint8_t *p = (uint8_t *)(0xE40000UL + (uint32_t)(row1 - 1) * 2048UL);
    int y;
    for (y = 0; y < 16; y++) {
        memset(p, 0, 64);
        memset(p + col0, 0xFF, (size_t)ncols);
        p += 128;
    }
    _iocs_b_super(ssp);
#else
    (void)row1; (void)col0; (void)ncols;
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

/* Decode one KVID frame directly into X68000 GVRAM (0xC00000, stride 512 words = 1024 bytes) */
static void kvid_decode_to_gvram(const uint8_t *src) {
#ifdef __m68k__
    int ssp = _iocs_b_super(0);
    uint16_t *line = (uint16_t *)(0xC00000UL + ((uint32_t)g_kvid.draw_y << 10) + ((uint32_t)g_kvid.draw_x << 1));
    const uint8_t *a0_src = src;
    uint16_t *a1_p = line;
    uint16_t *a2_line = line;
    uint32_t d0, d1, d2;

    __asm__ volatile (
        "1:\n\t"                        /* .kvid_loop */
        "moveq #0, %3\n\t"
        "move.b (%0)+, %3\n\t"
        "bmi.s 3f\n\t"                  /* 0x80..0xFF -> draw */
        "beq.s 7f\n\t"                  /* 0x00 -> END_FRAME */
        "cmpi.b #0x40, %3\n\t"
        "bcc.s 2f\n\t"                  /* 0x40..0x7F -> SKIP_PX */
        /* NEXT_LINES (1..63): a2 += op * 1024 */
        "lsl.l #8, %3\n\t"
        "add.l %3, %3\n\t"
        "add.l %3, %3\n\t"
        "adda.l %3, %2\n\t"
        "movea.l %2, %1\n\t"
        "bra.s 1b\n\t"
        "2:\n\t"                        /* SKIP_PX (0x40..0x7F) */
        "subi.w #0x3F, %3\n\t"
        "add.w %3, %3\n\t"
        "adda.w %3, %1\n\t"
        "bra.s 1b\n\t"
        "3:\n\t"                        /* draw: RUN or LITERAL */
        "cmpi.b #0xC0, %3\n\t"
        "bcc.s 5f\n\t"                  /* 0xC0..0xFF -> LITERAL */
        /* RUN (0x80..0xBF): n = op - 0x7F (1..64) */
        "subi.w #0x7F, %3\n\t"
        "moveq #0, %4\n\t"
        "move.b (%0)+, %4\n\t"
        "move.w %4, %5\n\t"
        "swap %4\n\t"
        "move.w %5, %4\n\t"
        "lsr.w #1, %3\n\t"
        "bcc.s 4f\n\t"
        "move.w %4, (%1)+\n\t"
        "4:\n\t"
        "subq.w #1, %3\n\t"
        "bmi.s 1b\n\t"
        "41:\n\t"
        "move.l %4, (%1)+\n\t"
        "dbra %3, 41b\n\t"
        "bra.s 1b\n\t"
        "5:\n\t"                        /* LITERAL (0xC0..0xFF) */
        "subi.w #0xC0, %3\n\t"          /* 0..63 for dbra */
        "moveq #0, %4\n\t"
        "6:\n\t"
        "move.b (%0)+, %4\n\t"
        "move.w %4, (%1)+\n\t"
        "dbra %3, 6b\n\t"
        "bra.s 1b\n\t"
        "7:\n\t"                        /* END_FRAME */
        : "+a"(a0_src), "+a"(a1_p), "+a"(a2_line), "=&d"(d0), "=&d"(d1), "=&d"(d2)
        :
        : "memory", "cc"
    );
    _iocs_b_super(ssp);
#else
    (void)src;
#endif
}

/* Read and draw the next single frame; returns 1 if drawn, 0 on EOF */
static int kvid_step_frame(void) {
    if (!g_kvid.active || !g_kvid.fp || g_kvid.cur_frame >= g_kvid.n_frames) return 0;

#ifdef __m68k__
    int t0 = _iocs_ontime().sec;
#endif
    uint8_t fhdr[4];
    if (fread(fhdr, 1, 4, g_kvid.fp) != 4) return 0;
    uint16_t psz = kvid_be16(fhdr + 2);
    if (psz > g_kvid.max_frame_bytes) return 0;
    if (fread(g_kvid.fbuf, 1, psz, g_kvid.fp) != psz) return 0;
#ifdef __m68k__
    int t1 = _iocs_ontime().sec;
    int dt_r = t1 - t0;
    if (dt_r < 0) dt_r += 8640000;
    g_kvid.read_cs_total += (uint32_t)dt_r;
#endif

    kvid_decode_to_gvram(g_kvid.fbuf);

#ifdef __m68k__
    int t2 = _iocs_ontime().sec;
    int dt_d = t2 - t1;
    if (dt_d < 0) dt_d += 8640000;
    g_kvid.decode_cs_total += (uint32_t)dt_d;
#endif
    g_kvid.cur_frame++;
    g_kvid.frames_drawn++;
    return 1;
}

/* Called from 10ms singing tick: catch up video to elapsed_cs */
static void kvid_poll_sync(uint32_t elapsed_cs) {
    if (!g_kvid.active || g_kvid.cur_frame >= g_kvid.n_frames) return;
    /* target frame = elapsed_cs * fps_q8 / 25600 (32-bit safe up to >1 hour @ 30fps) */
    uint32_t target = (elapsed_cs * (uint32_t)g_kvid.fps_q8) / 25600UL;
    if (target >= g_kvid.cur_frame) {
        kvid_step_frame();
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
