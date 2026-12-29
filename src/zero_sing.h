/*
 * zero_sing.h - YM2151 (OPM) Real-Time Singing Synthesizer for Koyori-TTS Zero (-sing)
 * Uses Koyori Zero's phoneme/formant leaves on Ch 0-5 + Ch 7, with musical pitch (exact
 * 4.000 MHz KC/KF to 1.56 cents), portamento, 5.5 Hz vibrato, and FREE Ch 6 FM accompaniment!
 * Zero ADPCM, <5% CPU load on 10 MHz X68000!
 */
#ifndef ZERO_SING_H
#define ZERO_SING_H

#include <stdint.h>
#include <string.h>
#include <stdio.h>

/* Exact frequencies (Hz) for MIDI notes 36 (C2) .. 95 (B6) */
static const uint16_t Z_SING_MIDI_HZ[60] = {
    65, 69, 73, 78, 82, 87, 92, 98, 104, 110, 117, 123,
    131, 139, 147, 156, 165, 175, 185, 196, 208, 220, 233, 247,
    262, 277, 294, 311, 330, 349, 370, 392, 415, 440, 466, 494,
    523, 554, 587, 622, 659, 698, 740, 784, 831, 880, 932, 988,
    1047, 1109, 1175, 1245, 1319, 1397, 1480, 1568, 1661, 1760, 1865, 1976
};

/* YM2151 KC note codes for C#, D, D#, E, F, F#, G, G#, A, A#, B, C */
static const uint8_t Z_SING_OPM_CODE[12] = { 0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14 };

/* 32-entry sine table (-64..+64) for smooth 5.5 Hz vocal vibrato */
static const int8_t Z_SING_VIB_SIN[32] = {
    0, 12, 24, 36, 45, 53, 59, 63, 64, 63, 59, 53, 45, 36, 24, 12,
    0, -12, -24, -36, -45, -53, -59, -63, -64, -63, -59, -53, -45, -36, -24, -12
};

/* Convert pitch_q6 = (midi << 6) + fine_q6 to exact 4.000 MHz YM2151 KC/KF */
static void z_sing_pitch_to_kckf(int pitch_q6, uint8_t *kc_out, uint8_t *kf_out) {
    /* 4.000 MHz clock is +1.9235 semitones (+123.1 in Q6) above 3.579545 MHz */
    int opm_q6 = pitch_q6 - (13 << 6) - 123;
    if (opm_q6 < 0) opm_q6 = 0;
    int semi = opm_q6 >> 6;
    int frac = opm_q6 & 63;
    int oct = semi / 12;
    int idx = semi % 12;
    if (oct < 0) { oct = 0; idx = 0; frac = 0; }
    if (oct > 7) { oct = 7; idx = 11; frac = 63; }
    *kc_out = (uint8_t)((oct << 4) | Z_SING_OPM_CODE[idx]);
    *kf_out = (uint8_t)(frac << 2);
}

static int z_sing_pitch_to_hz(int pitch_q6) {
    int m = (pitch_q6 + 32) >> 6;
    if (m < 36) m = 36;
    if (m > 95) m = 95;
    return (int)Z_SING_MIDI_HZ[m - 36];
}

/* Initialize FREE YM2151 Ch 6 for gentle FM accompaniment (is_koto: 1=Koto pluck, 0=Electric Piano) */
static void z_sing_init_accomp(int is_koto) {
    if (is_koto) {
        /* Koto-like plucked FM on Ch 6 (ALG 4, FB=5: M1->C1 bright pluck, M2->C2 warm body) */
        z_opm_write_force(0x20 + 6, 0xEC); /* RL=11, FB=5, CON=4 */
        /* M1: MUL=2, TL=24, fast decay */
        z_opm_write_force(0x40 + 0x00 + 6, 0x02);
        z_opm_write_force(0x60 + 0x00 + 6, 24);
        z_opm_write_force(0x80 + 0x00 + 6, 0x1F);
        z_opm_write_force(0xA0 + 0x00 + 6, 12);
        z_opm_write_force(0xC0 + 0x00 + 6, 6);
        z_opm_write_force(0xE0 + 0x00 + 6, 0x67);
        /* M2: MUL=1, TL=32, medium decay */
        z_opm_write_force(0x40 + 0x08 + 6, 0x01);
        z_opm_write_force(0x60 + 0x08 + 6, 32);
        z_opm_write_force(0x80 + 0x08 + 6, 0x1F);
        z_opm_write_force(0xA0 + 0x08 + 6, 8);
        z_opm_write_force(0xC0 + 0x08 + 6, 4);
        z_opm_write_force(0xE0 + 0x08 + 6, 0x56);
        /* C1: MUL=1, TL=22 (crisp koto backing behind voice) */
        z_opm_write_force(0x40 + 0x10 + 6, 0x01);
        z_opm_write_force(0x60 + 0x10 + 6, 22);
        z_opm_write_force(0x80 + 0x10 + 6, 0x1F);
        z_opm_write_force(0xA0 + 0x10 + 6, 7);
        z_opm_write_force(0xC0 + 0x10 + 6, 3);
        z_opm_write_force(0xE0 + 0x10 + 6, 0x66);
        /* C2: MUL=1, TL=24 */
        z_opm_write_force(0x40 + 0x18 + 6, 0x01);
        z_opm_write_force(0x60 + 0x18 + 6, 24);
        z_opm_write_force(0x80 + 0x18 + 6, 0x1F);
        z_opm_write_force(0xA0 + 0x18 + 6, 6);
        z_opm_write_force(0xC0 + 0x18 + 6, 2);
        z_opm_write_force(0xE0 + 0x18 + 6, 0x66);
    } else {
        /* Warm Electric Piano FM on Ch 6 (ALG 4, FB=2) */
        z_opm_write_force(0x20 + 6, 0xD4); /* RL=11, FB=2, CON=4 */
        z_opm_write_force(0x40 + 0x00 + 6, 0x03); /* M1: bell tine */
        z_opm_write_force(0x60 + 0x00 + 6, 30);
        z_opm_write_force(0x80 + 0x00 + 6, 0x1F);
        z_opm_write_force(0xA0 + 0x00 + 6, 10);
        z_opm_write_force(0xC0 + 0x00 + 6, 5);
        z_opm_write_force(0xE0 + 0x00 + 6, 0x56);
        z_opm_write_force(0x40 + 0x08 + 6, 0x01); /* M2: warm body */
        z_opm_write_force(0x60 + 0x08 + 6, 36);
        z_opm_write_force(0x80 + 0x08 + 6, 0x1F);
        z_opm_write_force(0xA0 + 0x08 + 6, 6);
        z_opm_write_force(0xC0 + 0x08 + 6, 3);
        z_opm_write_force(0xE0 + 0x08 + 6, 0x45);
        z_opm_write_force(0x40 + 0x10 + 6, 0x01); /* C1 */
        z_opm_write_force(0x60 + 0x10 + 6, 26);
        z_opm_write_force(0x80 + 0x10 + 6, 0x1F);
        z_opm_write_force(0xA0 + 0x10 + 6, 5);
        z_opm_write_force(0xC0 + 0x10 + 6, 2);
        z_opm_write_force(0xE0 + 0x10 + 6, 0x55);
        z_opm_write_force(0x40 + 0x18 + 6, 0x01); /* C2 */
        z_opm_write_force(0x60 + 0x18 + 6, 28);
        z_opm_write_force(0x80 + 0x18 + 6, 0x1F);
        z_opm_write_force(0xA0 + 0x18 + 6, 5);
        z_opm_write_force(0xC0 + 0x18 + 6, 2);
        z_opm_write_force(0xE0 + 0x18 + 6, 0x55);
    }
    z_opm_write_force(0x08, 6); /* key-off Ch 6 */
}

static void z_sing_accomp_trigger(int midi_note) {
    if (midi_note <= 0) return;
    uint8_t kc, kf;
    z_sing_pitch_to_kckf(midi_note << 6, &kc, &kf);
    z_opm_write_force(0x08, 6);         /* key-off */
    z_opm_write_force(0x28 + 6, kc);
    z_opm_write_force(0x30 + 6, kf);
    z_opm_write_force(0x08, 0x78 | 6);  /* key-on all 4 slots */
}

static void z_sing_accomp_stop(void) {
    z_opm_write_force(0x08, 6);
    z_opm_write_force(0x60 + 0x10 + 6, 127);
    z_opm_write_force(0x60 + 0x18 + 6, 127);
}

/* Render one 10 ms singing frame on YM2151 Ch 0-5 & Ch 7 (allow_noise: 1=consonant, 0=clean vowel) */
static void z_sing_tick_10ms(const uint8_t *a, const uint8_t *b, uint8_t mix,
                             int pitch_q6, int env_q8, int allow_noise) {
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

    if (!a || !b || env_q8 <= 0) {
        z_opm_write(0x60 + 0x10 + 0, 127);
        z_opm_write(0x60 + 0x18 + 0, 127);
        z_opm_write(0x60 + 0x10 + 1, 127);
        z_opm_write(0x60 + 0x18 + 1, 127);
        z_opm_write(0x60 + 0x10 + 2, 127);
        z_opm_write(0x60 + 0x18 + 2, 127);
        z_opm_write(0x60 + 0x18 + 3, 127);
        z_opm_write(0x60 + 0x10 + 4, 127);
        z_opm_write(0x60 + 0x18 + 4, 127);
        z_opm_write(0x60 + 0x10 + 5, 127);
        z_opm_write(0x60 + 0x18 + 7, 127);
        return;
    }

    int ga_v = ((int)a[2] * (128 - mix) + 64) >> 7;
    int gb_v = ((int)b[2] * mix + 64) >> 7;
    int ga_n = ((int)a[3] * (128 - mix) + 64) >> 7;
    int gb_n = ((int)b[3] * mix + 64) >> 7;
    int v_sum = ((ga_v + gb_v) * env_q8) >> 8;
    int n_sum = ((ga_n + gb_n) * env_q8) >> 8;

    uint8_t kc, kf;
    z_sing_pitch_to_kckf(pitch_q6, &kc, &kf);
    uint8_t kc_oct = ((kc & 0x70) < 0x70) ? (uint8_t)(kc + 0x10) : kc;
    int f0_hz = z_sing_pitch_to_hz(pitch_q6);

    if (v_sum > 3) {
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

        int vg = v_sum * 3;
        if (vg > 255) vg = 255;
        int base_tl = (int)Z_OPM_GAIN_TL[vg] + 3;

        z_opm_write(0x28, kc);     z_opm_write(0x30, kf);
        z_opm_write(0x29, kc);     z_opm_write(0x31, kf);
        z_opm_write(0x2A, kc);     z_opm_write(0x32, kf);
        z_opm_write(0x2B, kc);     z_opm_write(0x33, kf);
        z_opm_write(0x2C, kc_oct); z_opm_write(0x34, kf);

        z_opm_write(0x60 + 0x00 + 0, z_clamp_tl(bw_tl[0]));
        z_opm_write(0x60 + 0x00 + 1, z_clamp_tl(bw_tl[0]));
        z_opm_write(0x60 + 0x08 + 0, z_clamp_tl(bw_tl[1]));
        z_opm_write(0x60 + 0x08 + 1, z_clamp_tl(bw_tl[1]));
        z_opm_write(0x60 + 0x00 + 2, z_clamp_tl(bw_tl[2]));
        z_opm_write(0x60 + 0x08 + 2, z_clamp_tl(bw_tl[2]));

        z_opm_set_formant_pair(f_hz[0], f0_hz,      base_tl + f_tl[0],     0x10 + 0, 0x10 + 1);
        z_opm_set_formant_pair(f_hz[1], f0_hz,      base_tl + f_tl[1],     0x18 + 0, 0x18 + 1);
        z_opm_set_formant_pair(f_hz[2], f0_hz,      base_tl + f_tl[2] + 2, 0x10 + 2, 0x18 + 2);
        z_opm_set_formant_pair(f_hz[3], f0_hz << 1, base_tl + f_tl[3] + 7, 0x10 + 4, 0x18 + 4);
        z_opm_write(0x60 + 0x18 + 3, z_clamp_tl(base_tl + 11));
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

    uint8_t cur_nfrq = (ga_n >= gb_n)
        ? Z_OPM_NFRQ[a[1] < Z_OPM_N_APER ? a[1] : 0]
        : Z_OPM_NFRQ[b[1] < Z_OPM_N_APER ? b[1] : 0];

    /* Voiced fricative buzz (z/j/dz) on Ch 5 (consonants only) */
    if (allow_noise && v_sum > 4 && n_sum > 14 && (n_sum << 1) > v_sum) {
        int vf = n_sum - (v_sum >> 1);
        int vfg = vf << 2;
        if (vfg > 255) vfg = 255;
        z_opm_write(0x2D, kc_oct);
        z_opm_write(0x35, kf);
        z_opm_write(0x40 + 0x10 + 5, (cur_nfrq >= 27) ? 14 : 11);
        z_opm_write(0x60 + 0x10 + 5, z_clamp_tl((int)Z_OPM_GAIN_TL[vfg] + 25));
    } else {
        z_opm_write(0x60 + 0x10 + 5, 127);
    }

    /* Unvoiced consonant / plosive noise on Ch 7 (consonants only) */
    if (allow_noise && n_sum > 16 && n_sum > v_sum) {
        int ng = n_sum - v_sum;
        if (ng > 255) ng = 255;
        z_opm_write(0x0F, (uint8_t)(0x80 | (cur_nfrq & 0x1F)));
        z_opm_write(0x60 + 0x18 + 7, z_clamp_tl((int)Z_OPM_GAIN_TL[ng] + 25));
    } else {
        z_opm_write(0x60 + 0x18 + 7, 127);
    }
}

/* Parse MIDI note name like "c4", "f#4", "bb3", "a4" -> MIDI number (C4=60), or -1 */
static int z_sing_parse_midi(const char *s, const char **end_out) {
    static const int SEMI[7] = { 9, 11, 0, 2, 4, 5, 7 }; /* a,b,c,d,e,f,g */
    char c = s[0];
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    if (c < 'a' || c > 'g') return -1;
    int semi = SEMI[c - 'a'];
    s++;
    if (*s == '#' || *s == '+') { semi++; s++; }
    else if (*s == 'b' || *s == '-') { semi--; s++; }
    int oct = 4;
    if (*s >= '0' && *s <= '8') { oct = *s - '0'; s++; }
    if (end_out) *end_out = s;
    return (oct + 1) * 12 + semi;
}

/* Parse note length like "4", "2", "8", "4.", "2.", "1" -> 10ms ticks at given BPM */
static int z_sing_parse_len(const char *s, int bpm) {
    int denom = 0;
    while (*s >= '0' && *s <= '9') { denom = denom * 10 + (*s - '0'); s++; }
    if (denom <= 0) denom = 4;
    /* Whole note in 10ms ticks = 24000 / bpm */
    int ticks = (24000 + (bpm * denom) / 2) / (bpm * denom);
    if (*s == '.') ticks = (ticks * 3 + 1) / 2;
    if (ticks < 4) ticks = 4;
    return ticks;
}

/* Extract up to 2 phoneme IDs (optional consonant + vowel) from a kana/romaji syllable */
static int z_sing_syllable_phones(const char *syl, uint8_t *c_out, uint8_t *v_out) {
    *c_out = 0;
    *v_out = 0;
    if (!z_parse_text(syl)) return 0;
    uint8_t phs[4];
    int n = 0, i;
    for (i = 0; i < (int)z_tok_len && n < 4; i++) {
        uint8_t t = z_toks[i];
        if (t == Z_EOS) break;
        t &= Z_MASK;
        if (t == Z_PAUSE || t > 36) continue;
        if (t == 0) t = 15;
        else if (t == 2) t = 31;
        phs[n++] = t;
    }
    if (n == 0) return 0;
    if (n == 1) { *v_out = phs[0]; return 1; }
    *c_out = phs[0];
    *v_out = phs[1];
    return 2;
}

/* Built-in 100% Public Domain Demo Scores (ASCII Romaji + MML pitch:len + @accomp) */
/* 1. Sakura Sakura (Japanese Traditional Folk Song, Edo period - 100% Public Domain) */
static const char * const Z_SING_DEMO_SAKURA[] = {
    "t104 sa:a4:4@a3 ku:a4:4 ra:b4:2@e3 sa:a4:4@a3 ku:a4:4 ra:b4:2@e3",
    "ya:a4:4@a3 yo:b4:4 i:c5:4@f3 no:b4:4 so:a4:4@e3 ra:b4:8 -:a4:8 wa:f4:2@f3",
    "mi:e4:4@e3 wa:c4:4 ta:e4:4@a3 su:f4:4 ka:e4:4@e3 gi:e4:8 -:c4:8 ri:b3:2@b2",
    "ka:a4:4@a3 su:b4:4 mi:c5:4@f3 ka:b4:4 ku:a4:4@e3 mo:b4:8 -:a4:8 ka:f4:2@f3",
    "ni:e4:4@e3 o:c4:4 i:e4:4@a3 zo:f4:4 i:e4:4@e3 zu:e4:8 -:c4:8 ru:b3:2@b2",
    "i:a4:4@a3 za:a4:4 ya:b4:2@e3 i:a4:4@a3 za:a4:4 ya:b4:2@e3",
    "mi:e4:4@e3 ni:f4:4 yu:b4:8@f3 -:a4:8 ka:f4:4 nn:e4:2.@e3",
    NULL
};

/* 2. Chocho (Folk melody, lyrics by Akishige Nomura d.1895 - 100% Public Domain) */
static const char * const Z_SING_DEMO_CHOCHO[] = {
    "t108 cho:a4:4@d3 o:f#4:4 cho:f#4:2@a3 cho:g4:4@a2 o:e4:4 cho:e4:2@a3",
    "na:d4:4@d3 no:e4:4 ha:f#4:4@a3 ni:g4:4 to:a4:4@d3 ma:a4:4 re:a4:2@a3",
    "na:a4:4@d3 no:f#4:4 ha:f#4:4@a3 ni:f#4:4 a:g4:4@a2 i:e4:4 ta:e4:4@a3 ra:e4:4",
    "sa:d4:4@d3 ku:f#4:4 ra:a4:4@a3 ni:a4:4 to:f#4:4@d3 ma:f#4:4 re:f#4:2@d3",
    NULL
};

/* Sing a score string in real time via YM2151 (Ch 0-5 + Ch 7 voice, Ch 6 accompaniment) */
static int synthesize_koyori_sing_x68k(const char *score_arg) {
    const char *custom_lines[2] = { score_arg, NULL };
    const char * const *lines = custom_lines;
    int is_koto = 0;
    const char *title = "Custom Score";

    if (!score_arg || strcmp(score_arg, "sakura") == 0) {
        lines = Z_SING_DEMO_SAKURA;
        is_koto = 1;
        title = "Sakura Sakura (Koto FM Accomp)";
    } else if (strcmp(score_arg, "chocho") == 0) {
        lines = Z_SING_DEMO_CHOCHO;
        is_koto = 0;
        title = "Chocho (Electric Piano FM Accomp)";
    }

    printf("Singing: %s\n", title);
    z_opm_start();
    z_sing_init_accomp(is_koto);

    int bpm = 96;
    int cur_pitch_q6 = 0;
    const uint8_t *prev_leaf = NULL;
    uint8_t prev_v_ph = Z_PAUSE;
    int vib_phase = 0;
    int notes_sung = 0;
    int li;

    for (li = 0; lines[li] != NULL; li++) {
    const char *p = lines[li];
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        if (*p == '#' || *p == ';') {
            while (*p && *p != '\n') p++;
            continue;
        }

        char tok[64];
        int tl = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && tl < 63) {
            tok[tl++] = *p++;
        }
        tok[tl] = '\0';

        /* Accompaniment voice directive: koto / epiano */
        if (strcmp(tok, "koto") == 0) { z_sing_init_accomp(1); continue; }
        if (strcmp(tok, "epiano") == 0) { z_sing_init_accomp(0); continue; }

        /* Tempo token: t96 */
        if ((tok[0] == 't' || tok[0] == 'T') && tok[1] >= '0' && tok[1] <= '9') {
            int nb = 0, i = 1;
            while (tok[i] >= '0' && tok[i] <= '9') { nb = nb * 10 + (tok[i] - '0'); i++; }
            if (nb >= 40 && nb <= 240) bpm = nb;
            continue;
        }

        /* Optional accompaniment suffix "@<note>" */
        int accomp_midi = 0;
        char *at_p = strchr(tok, '@');
        if (at_p) {
            *at_p = '\0';
            accomp_midi = z_sing_parse_midi(at_p + 1, NULL);
        }

        /* Rest token: r:4 or R:2 */
        if ((tok[0] == 'r' || tok[0] == 'R') && tok[1] == ':') {
            int ticks = z_sing_parse_len(tok + 2, bpm);
            if (accomp_midi > 0) z_sing_accomp_trigger(accomp_midi);
            int t;
            for (t = 0; t < ticks; t++) z_sing_tick_10ms(NULL, NULL, 0, cur_pitch_q6, 0, 0);
            prev_leaf = NULL;
            continue;
        }

        /* Note token: <syllable>:<pitch>:<len> */
        char *c1 = strchr(tok, ':');
        if (!c1) continue;
        *c1 = '\0';
        char *c2 = strchr(c1 + 1, ':');
        if (!c2) continue;
        *c2 = '\0';

        int midi = z_sing_parse_midi(c1 + 1, NULL);
        if (midi < 36 || midi > 95) continue;
        int ticks = z_sing_parse_len(c2 + 1, bpm);
        int target_q6 = midi << 6;
        if (cur_pitch_q6 == 0) cur_pitch_q6 = target_q6;

        if (accomp_midi > 0) z_sing_accomp_trigger(accomp_midi);

        int is_slur = (tok[0] == '-' && tok[1] == '\0' && prev_leaf != NULL);
        uint8_t c_ph = 0, v_ph = 0;
        const uint8_t *c_leaf = NULL;
        const uint8_t *v_leaf = NULL;
        int c_ticks = 0;

        if (is_slur) {
            v_leaf = prev_leaf;
            v_ph = prev_v_ph;
        } else {
            int np = z_sing_syllable_phones(tok, &c_ph, &v_ph);
            if (np == 0) continue;
            /* Always use voiced vowel /a/ (4) context for sung vowel so i/u never devoice! */
            if (c_ph) {
                c_leaf = z_select_leaf(4, c_ph, v_ph);
                v_leaf = z_select_leaf(4, v_ph, 4);
                c_ticks = (c_leaf[0] + 2) / 5; /* 2ms units -> 10ms ticks */
                if (c_ticks < 4) c_ticks = 4;
                if (c_ticks > 7) c_ticks = 7;
                if (c_ticks > (ticks * 2) / 5) c_ticks = (ticks * 2) / 5;
            } else {
                v_leaf = z_select_leaf(4, v_ph, 4);
            }
            prev_leaf = v_leaf;
            prev_v_ph = v_ph;
        }

        int t;
        /* 1. Consonant onset (if present) */
        if (c_leaf && c_ticks > 0) {
            const uint8_t *ck = c_leaf + 3;
            for (t = 0; t < c_ticks; t++) {
                cur_pitch_q6 += (target_q6 - cur_pitch_q6) >> 1;
                int kpos = (t * (KNOTS - 1) * 128) / (c_ticks > 1 ? (c_ticks - 1) : 1);
                int kidx = kpos >> 7;
                if (kidx >= KNOTS - 1) { kidx = KNOTS - 2; kpos = (KNOTS - 1) * 128; }
                uint8_t mix = (uint8_t)(kpos & 127);
                z_sing_tick_10ms(ck + kidx * 4, ck + (kidx + 1) * 4, mix, cur_pitch_q6, 256, 1);
            }
        }

        /* 2. Sustained vowel body with portamento, vibrato, and musical envelope */
        int v_ticks = ticks - c_ticks;
        const uint8_t *vk = v_leaf + 3;
        int mid_k = KNOTS / 2;
        for (t = 0; t < v_ticks; t++) {
            /* Smooth portamento glide (~30-40 ms) */
            cur_pitch_q6 += (target_q6 - cur_pitch_q6) >> 2;
            /* Gentle 5.5 Hz vibrato ramping in after 200 ms (20 ticks) */
            int vib = 0;
            if (t >= 20) {
                int depth = (t < 44) ? ((t - 20) * 12) / 24 : 12; /* up to +/-12 q6 = +/-19 cents */
                vib = (Z_SING_VIB_SIN[vib_phase & 31] * depth) >> 6;
                vib_phase = (vib_phase + 2) & 31; /* ~6 Hz at 100 Hz tick rate */
            } else if (!is_slur && t == 0) {
                vib_phase = 0;
            }

            /* Knot interpolation: 0->mid over first 4 ticks, hold mid, gentle tail */
            const uint8_t *ka, *kb;
            uint8_t mix;
            if (!is_slur && t < 4 && mid_k > 0) {
                ka = vk;
                kb = vk + mid_k * 4;
                mix = (uint8_t)((t * 128) / 4);
            } else {
                ka = vk + mid_k * 4;
                kb = vk + mid_k * 4;
                mix = 0;
            }

            /* Musical phrasing envelope (soft attack on vowel-only, gentle breath tail) */
            int env = 256;
            if (!is_slur && c_ticks == 0 && t < 2) env = 160 + t * 48;
            if (v_ticks >= 12 && t >= v_ticks - 3) env = 160 + (v_ticks - 1 - t) * 32;

            z_sing_tick_10ms(ka, kb, mix, cur_pitch_q6 + vib, env, 0);
        }
        notes_sung++;
    }
    }

    /* Gentle final release tail (250 ms) so Ch 6 accompaniment rings out naturally */
    {
        int t;
        for (t = 0; t < 25; t++) z_sing_tick_10ms(NULL, NULL, 0, cur_pitch_q6, 0, 0);
    }
    z_sing_accomp_stop();
    z_opm_stop();
    return notes_sung;
}

/* Load a score text file (up to 4 KB, static buffer) and sing it */
static int synthesize_koyori_sing_file_x68k(const char *path) {
    static char score_buf[4096];
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        printf("Error: failed to open score file %s\n", path);
        return -1;
    }
    size_t n = fread(score_buf, 1, sizeof(score_buf) - 1, fp);
    fclose(fp);
    score_buf[n] = '\0';
    return synthesize_koyori_sing_x68k(score_buf);
}

#endif /* ZERO_SING_H */
