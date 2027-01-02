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

/* Ch 6 accompaniment voice modes: 0=epiano, 1=koto, 2=bass, 3=bell */
static int z_sing_accomp_voice = 0;

/* Initialize FREE YM2151 Ch 6 for FM accompaniment (solo voice) */
static void z_sing_init_accomp(int voice_id) {
    z_sing_accomp_voice = voice_id;
    if (voice_id == 1) {
        /* 1: Koto-like plucked FM on Ch 6 (ALG 4, FB=5) */
        z_opm_write_force(0x20 + 6, 0xEC); /* RL=11, FB=5, CON=4 */
        z_opm_write_force(0x40 + 0x00 + 6, 0x02); z_opm_write_force(0x60 + 0x00 + 6, 24);
        z_opm_write_force(0x80 + 0x00 + 6, 0x1F); z_opm_write_force(0xA0 + 0x00 + 6, 12);
        z_opm_write_force(0xC0 + 0x00 + 6, 6);    z_opm_write_force(0xE0 + 0x00 + 6, 0x67);
        z_opm_write_force(0x40 + 0x08 + 6, 0x01); z_opm_write_force(0x60 + 0x08 + 6, 32);
        z_opm_write_force(0x80 + 0x08 + 6, 0x1F); z_opm_write_force(0xA0 + 0x08 + 6, 8);
        z_opm_write_force(0xC0 + 0x08 + 6, 4);    z_opm_write_force(0xE0 + 0x08 + 6, 0x56);
        z_opm_write_force(0x40 + 0x10 + 6, 0x01); z_opm_write_force(0x60 + 0x10 + 6, 18);
        z_opm_write_force(0x80 + 0x10 + 6, 0x1F); z_opm_write_force(0xA0 + 0x10 + 6, 7);
        z_opm_write_force(0xC0 + 0x10 + 6, 3);    z_opm_write_force(0xE0 + 0x10 + 6, 0x66);
        z_opm_write_force(0x40 + 0x18 + 6, 0x01); z_opm_write_force(0x60 + 0x18 + 6, 20);
        z_opm_write_force(0x80 + 0x18 + 6, 0x1F); z_opm_write_force(0xA0 + 0x18 + 6, 6);
        z_opm_write_force(0xC0 + 0x18 + 6, 2);    z_opm_write_force(0xE0 + 0x18 + 6, 0x66);
    } else if (voice_id == 2) {
        /* 2: Punchy Synth Bass FM on Ch 6 (ALG 4, FB=6) */
        z_opm_write_force(0x20 + 6, 0xF4); /* RL=11, FB=6, CON=4 */
        z_opm_write_force(0x40 + 0x00 + 6, 0x01); z_opm_write_force(0x60 + 0x00 + 6, 18);
        z_opm_write_force(0x80 + 0x00 + 6, 0x1F); z_opm_write_force(0xA0 + 0x00 + 6, 11);
        z_opm_write_force(0xC0 + 0x00 + 6, 4);    z_opm_write_force(0xE0 + 0x00 + 6, 0x57);
        z_opm_write_force(0x40 + 0x08 + 6, 0x02); z_opm_write_force(0x60 + 0x08 + 6, 26);
        z_opm_write_force(0x80 + 0x08 + 6, 0x1F); z_opm_write_force(0xA0 + 0x08 + 6, 9);
        z_opm_write_force(0xC0 + 0x08 + 6, 3);    z_opm_write_force(0xE0 + 0x08 + 6, 0x46);
        z_opm_write_force(0x40 + 0x10 + 6, 0x01); z_opm_write_force(0x60 + 0x10 + 6, 16);
        z_opm_write_force(0x80 + 0x10 + 6, 0x1F); z_opm_write_force(0xA0 + 0x10 + 6, 6);
        z_opm_write_force(0xC0 + 0x10 + 6, 3);    z_opm_write_force(0xE0 + 0x10 + 6, 0x46);
        z_opm_write_force(0x40 + 0x18 + 6, 0x01); z_opm_write_force(0x60 + 0x18 + 6, 18);
        z_opm_write_force(0x80 + 0x18 + 6, 0x1F); z_opm_write_force(0xA0 + 0x18 + 6, 6);
        z_opm_write_force(0xC0 + 0x18 + 6, 3);    z_opm_write_force(0xE0 + 0x18 + 6, 0x46);
    } else if (voice_id == 3) {
        /* 3: Shimmering FM Bell / Music Box on Ch 6 (ALG 4, FB=1) */
        z_opm_write_force(0x20 + 6, 0xCC); /* RL=11, FB=1, CON=4 */
        z_opm_write_force(0x40 + 0x00 + 6, 0x07); z_opm_write_force(0x60 + 0x00 + 6, 26);
        z_opm_write_force(0x80 + 0x00 + 6, 0x1F); z_opm_write_force(0xA0 + 0x00 + 6, 8);
        z_opm_write_force(0xC0 + 0x00 + 6, 4);    z_opm_write_force(0xE0 + 0x00 + 6, 0x55);
        z_opm_write_force(0x40 + 0x08 + 6, 0x03); z_opm_write_force(0x60 + 0x08 + 6, 34);
        z_opm_write_force(0x80 + 0x08 + 6, 0x1F); z_opm_write_force(0xA0 + 0x08 + 6, 6);
        z_opm_write_force(0xC0 + 0x08 + 6, 3);    z_opm_write_force(0xE0 + 0x08 + 6, 0x45);
        z_opm_write_force(0x40 + 0x10 + 6, 0x02); z_opm_write_force(0x60 + 0x10 + 6, 20);
        z_opm_write_force(0x80 + 0x10 + 6, 0x1F); z_opm_write_force(0xA0 + 0x10 + 6, 5);
        z_opm_write_force(0xC0 + 0x10 + 6, 3);    z_opm_write_force(0xE0 + 0x10 + 6, 0x45);
        z_opm_write_force(0x40 + 0x18 + 6, 0x01); z_opm_write_force(0x60 + 0x18 + 6, 22);
        z_opm_write_force(0x80 + 0x18 + 6, 0x1F); z_opm_write_force(0xA0 + 0x18 + 6, 5);
        z_opm_write_force(0xC0 + 0x18 + 6, 3);    z_opm_write_force(0xE0 + 0x18 + 6, 0x45);
    } else {
        /* 0: Warm Electric Piano FM on Ch 6 (ALG 4, FB=2) */
        z_opm_write_force(0x20 + 6, 0xD4); /* RL=11, FB=2, CON=4 */
        z_opm_write_force(0x40 + 0x00 + 6, 0x03); z_opm_write_force(0x60 + 0x00 + 6, 30);
        z_opm_write_force(0x80 + 0x00 + 6, 0x1F); z_opm_write_force(0xA0 + 0x00 + 6, 10);
        z_opm_write_force(0xC0 + 0x00 + 6, 5);    z_opm_write_force(0xE0 + 0x00 + 6, 0x56);
        z_opm_write_force(0x40 + 0x08 + 6, 0x01); z_opm_write_force(0x60 + 0x08 + 6, 36);
        z_opm_write_force(0x80 + 0x08 + 6, 0x1F); z_opm_write_force(0xA0 + 0x08 + 6, 6);
        z_opm_write_force(0xC0 + 0x08 + 6, 3);    z_opm_write_force(0xE0 + 0x08 + 6, 0x45);
        z_opm_write_force(0x40 + 0x10 + 6, 0x01); z_opm_write_force(0x60 + 0x10 + 6, 22);
        z_opm_write_force(0x80 + 0x10 + 6, 0x1F); z_opm_write_force(0xA0 + 0x10 + 6, 5);
        z_opm_write_force(0xC0 + 0x10 + 6, 2);    z_opm_write_force(0xE0 + 0x10 + 6, 0x55);
        z_opm_write_force(0x40 + 0x18 + 6, 0x01); z_opm_write_force(0x60 + 0x18 + 6, 24);
        z_opm_write_force(0x80 + 0x18 + 6, 0x1F); z_opm_write_force(0xA0 + 0x18 + 6, 5);
        z_opm_write_force(0xC0 + 0x18 + 6, 2);    z_opm_write_force(0xE0 + 0x18 + 6, 0x55);
    }
    z_opm_write_force(0x08, 6); /* key-off Ch 6 */
}

/*
 * Trigger Ch 6 accompaniment:
 *   chord_type == 0: single note using current solo voice (epiano/koto/bass/bell)
 *   chord_type == 'M': 4-voice Just-Intonation Major triad (2:4:5:6 @ root-24)
 *   chord_type == 'm': 4-voice Just-Intonation Minor triad (5:10:12:15 @ root-40)
 *   chord_type == '7': 4-voice Dominant 7th chord         (4:5:6:7 @ root-24)
 *   chord_type == 's': 4-voice Sus4 chord                 (3:6:8:9 @ root-31)
 *   chord_type == '5': 4-voice Power 5th chord            (1:2:3:4 @ root-12)
 */
static void z_sing_accomp_trigger(int midi_note, char chord_type) {
    if (midi_note <= 0) return;
    static int ch6_was_chord = 0;

    if (chord_type == 0) {
        if (ch6_was_chord) {
            z_sing_init_accomp(z_sing_accomp_voice);
            ch6_was_chord = 0;
        }
        uint8_t kc, kf;
        z_sing_pitch_to_kckf(midi_note << 6, &kc, &kf);
        z_opm_write_force(0x08, 6);
        z_opm_write_force(0x28 + 6, kc);
        z_opm_write_force(0x30 + 6, kf);
        z_opm_write_force(0x08, 0x78 | 6);
        return;
    }

    /* 1-channel 4-voice simultaneous chord via YM2151 ALG 7 (4 parallel sine carriers!) */
    static const uint8_t SLOT_OFF[4] = { 0x00, 0x08, 0x10, 0x18 };
    uint8_t muls[4];
    uint8_t tls[4] = { 24, 26, 28, 28 };
    int base_midi = midi_note;

    if (chord_type == 'M') {
        base_midi = midi_note - 24;
        muls[0] = 2; muls[1] = 4; muls[2] = 5; muls[3] = 6;
    } else if (chord_type == 'm') {
        base_midi = midi_note - 40;
        while (base_midi < 18) base_midi += 12; /* keep minor triad warm in oct 3-4 (18..29) */
        muls[0] = 5; muls[1] = 10; muls[2] = 12; muls[3] = 15;
        tls[0] = 24; tls[1] = 27; tls[2] = 29; tls[3] = 29;
    } else if (chord_type == '7') {
        base_midi = midi_note - 24;
        muls[0] = 4; muls[1] = 5; muls[2] = 6; muls[3] = 7;
    } else if (chord_type == 's') {
        base_midi = midi_note - 31;
        while (base_midi < 18) base_midi += 12;
        muls[0] = 3; muls[1] = 6; muls[2] = 8; muls[3] = 9;
    } else { /* '5' power fifth */
        base_midi = midi_note - 12;
        muls[0] = 1; muls[1] = 2; muls[2] = 3; muls[3] = 4;
    }
    while (base_midi < 18) base_midi += 12;

    uint8_t kc, kf;
    z_sing_pitch_to_kckf(base_midi << 6, &kc, &kf);
    z_opm_write_force(0x08, 6); /* key-off */
    z_opm_write_force(0x20 + 6, 0xCF); /* RL=11, FB=1 (warm M1 bass), CON=7 (4-op parallel chord!) */
    int s;
    for (s = 0; s < 4; s++) {
        uint8_t op = (uint8_t)(SLOT_OFF[s] + 6);
        z_opm_write_force((uint8_t)(0x40 + op), muls[s]);
        z_opm_write_force((uint8_t)(0x60 + op), tls[s]);
        z_opm_write_force((uint8_t)(0x80 + op), 0x1E); /* fast soft attack */
        z_opm_write_force((uint8_t)(0xA0 + op), 5);    /* gentle organ/pad decay */
        z_opm_write_force((uint8_t)(0xC0 + op), 2);
        z_opm_write_force((uint8_t)(0xE0 + op), 0x45);
    }
    z_opm_write_force(0x28 + 6, kc);
    z_opm_write_force(0x30 + 6, kf);
    z_opm_write_force(0x08, 0x78 | 6); /* key-on all 4 chord voices simultaneously! */
    ch6_was_chord = 1;
}

static void z_sing_accomp_stop(void) {
    z_opm_write_force(0x08, 6);
    z_opm_write_force(0x60 + 0x10 + 6, 127);
    z_opm_write_force(0x60 + 0x18 + 6, 127);
}

static void z_kar_tick_10ms(void);

/* Expression / breath state (10ms singing tick modifiers) */
static int z_sing_breath_tl = 127; /* Ch 7 soft breath/whisper TL for current tick (auto-resets to 127) */
static int z_sing_expr_dyn  = 256; /* Current dynamics (165=p .. 288=ff) for spectral brightness/passion */

/* Render one 10 ms singing frame on YM2151 Ch 0-5 & Ch 7 (allow_noise: 1=consonant, 0=clean vowel) */
static void z_sing_tick_10ms(const uint8_t *a, const uint8_t *b, uint8_t mix,
                             int pitch_q6, int env_q8, int allow_noise) {
    int breath_tl = z_sing_breath_tl;
    z_sing_breath_tl = 127; /* auto-reset each 10ms tick */
    z_fm_frames++;
    int audio_behind = 0;
#ifdef __m68k__
    z_fm_next_cs++;
    if (z_fm_next_cs >= 8640000) z_fm_next_cs -= 8640000;
    {
        int now0 = _iocs_ontime().sec;
        int lag0 = now0 - z_fm_next_cs;
        if (lag0 < -4320000) lag0 += 8640000;
        kvid_lag_record((uint32_t)z_fm_frames, lag0);
        if (lag0 > 0) {
            audio_behind = 1;
        } else if (lag0 < 0) {
            for (;;) {
                int now = _iocs_ontime().sec;
                int diff = now - z_fm_next_cs;
                if (diff < -4320000) diff += 8640000;
                if (diff >= 0) break;
            }
        }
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
        if (breath_tl < 127) {
            /* Soft inhaled breath sound on YM2151 Ch 7 hardware noise */
            z_opm_write(0x0F, (uint8_t)(0x80 | 24));
            z_opm_write(0x60 + 0x18 + 7, z_clamp_tl(breath_tl));
        } else {
            z_opm_write(0x60 + 0x18 + 7, 127);
        }
        if (!audio_behind) kvid_poll_sync((uint32_t)z_fm_frames);
        z_kar_tick_10ms();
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

    /* Dynamics & pitch-linked vocal timbre ("passion" on f/ff/high notes, "soft/whisper" on p/mp) */
    int passion = 0, soft = 0;
    if (!allow_noise) {
        if (z_sing_expr_dyn >= 256) passion += (z_sing_expr_dyn - 228) >> 4;
        if (f0_hz >= 340) passion += (f0_hz - 320) >> 6;
        if (passion > 4) passion = 4;
        if (z_sing_expr_dyn <= 196) {
            soft = (228 - z_sing_expr_dyn) >> 4;
            if (soft > 4) soft = 4;
        }
    }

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

        /* Subtle high-register formant lift (+0.8..3.9%) with zero 32-bit DIVS */
        if (z_fm_formant_pct != 100) {
            int fmt_q8 = (z_fm_formant_pct * 256 + 50) / 100;
            for (k = 0; k < 4; k++) f_hz[k] = (f_hz[k] * fmt_q8) >> 8;
        }
        if (f0_hz > 350) {
            int lift = (f0_hz - 350) >> 5;
            if (lift > 5) lift = 5;
            for (k = 0; k < 4; k++) f_hz[k] += (f_hz[k] * lift) >> 7;
        }

        int vg = v_sum * 3;
        if (vg > 255) vg = 255;
        int base_tl = (int)Z_OPM_GAIN_TL[vg] + 3;

        z_opm_write(0x28, kc);     z_opm_write(0x30, kf);
        z_opm_write(0x29, kc);     z_opm_write(0x31, kf);
        z_opm_write(0x2A, kc);     z_opm_write(0x32, kf);
        z_opm_write(0x2B, kc);     z_opm_write(0x33, kf);
        z_opm_write(0x2C, kc_oct); z_opm_write(0x34, kf);

        /* Modulator bandwidth sharpened on passionate f/ff, softened on p/mp */
        int bw_delta = soft - passion;
        z_opm_write(0x60 + 0x00 + 0, z_clamp_tl(bw_tl[0] + bw_delta));
        z_opm_write(0x60 + 0x00 + 1, z_clamp_tl(bw_tl[0] + bw_delta));
        z_opm_write(0x60 + 0x08 + 0, z_clamp_tl(bw_tl[1] + bw_delta));
        z_opm_write(0x60 + 0x08 + 1, z_clamp_tl(bw_tl[1] + bw_delta));
        z_opm_write(0x60 + 0x00 + 2, z_clamp_tl(bw_tl[2] + bw_delta));
        z_opm_write(0x60 + 0x08 + 2, z_clamp_tl(bw_tl[2] + bw_delta));

        z_opm_set_formant_pair(f_hz[0], f0_hz,      base_tl + f_tl[0],                  0x10 + 0, 0x10 + 1);
        z_opm_set_formant_pair(f_hz[1], f0_hz,      base_tl + f_tl[1],                  0x18 + 0, 0x18 + 1);
        z_opm_set_formant_pair(f_hz[2], f0_hz,      base_tl + f_tl[2] + 2 - passion + soft, 0x10 + 2, 0x18 + 2);
        z_opm_set_formant_pair(f_hz[3], f0_hz << 1, base_tl + f_tl[3] + 7 - passion + soft, 0x10 + 4, 0x18 + 4);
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

    /* Unvoiced consonant / plosive noise, or soft breath/whisper overlay on Ch 7 */
    if (allow_noise && n_sum > 16 && n_sum > v_sum) {
        int ng = n_sum - v_sum;
        if (ng > 255) ng = 255;
        z_opm_write(0x0F, (uint8_t)(0x80 | (cur_nfrq & 0x1F)));
        z_opm_write(0x60 + 0x18 + 7, z_clamp_tl((int)Z_OPM_GAIN_TL[ng] + 25));
    } else if (breath_tl < 127) {
        z_opm_write(0x0F, (uint8_t)(0x80 | 22));
        z_opm_write(0x60 + 0x18 + 7, z_clamp_tl(breath_tl));
    } else if (soft >= 2 && v_sum > 8) {
        /* Subtle whisper airiness on p / mp soft singing */
        z_opm_write(0x0F, (uint8_t)(0x80 | 22));
        z_opm_write(0x60 + 0x18 + 7, (uint8_t)(60 - (soft - 2) * 2));
    } else {
        z_opm_write(0x60 + 0x18 + 7, 127);
    }
    if (!audio_behind) kvid_poll_sync((uint32_t)z_fm_frames);
    z_kar_tick_10ms();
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

/* Parse note length like "4", "8", "16", "32", "4.", "8t" (triplet), or exact 10ms ticks "=12" */
static int z_sing_parse_len_acc(const char *s, int bpm, int *rem_io) {
    if (*s == '=') {
        int cs = 0;
        s++;
        while (*s >= '0' && *s <= '9') { cs = cs * 10 + (*s - '0'); s++; }
        if (cs < 1) cs = 1;
        return cs;
    }
    int denom = 0;
    while (*s >= '0' && *s <= '9') { denom = denom * 10 + (*s - '0'); s++; }
    if (denom <= 0) denom = 4;
    int dot = 0, triplet = 0;
    while (*s == '.' || *s == 't' || *s == 'T') {
        if (*s == '.') dot = 1;
        else triplet = 1;
        s++;
    }
    /* Exact 10ms ticks = 24000 / (bpm * denom) * (dot ? 3/2 : 1) * (triplet ? 2/3 : 1) */
    int mul = (dot ? 3 : 2) * (triplet ? 2 : 3);
    int div = denom * 6;
    int q = (24000 * mul) / div; /* ticks * bpm */
    int num = q + *rem_io;
    int ticks = num / bpm;
    *rem_io = num % bpm;
    if (ticks < 2) ticks = 2;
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

static int z_sing_cli_transpose = 0;
static const char *z_sing_bgm_path = NULL;
static int z_sing_bgm_disabled = 0;        /* 1 when -nobgm is specified */
static int z_sing_bgm_adpcm_mode = 0x0403; /* 15625 Hz stereo-both */
static int z_sing_ch6_mode = 0;            /* 0=auto (off when -bgm), 1=force on, -1=force off */
static int z_sing_cli_delay_cs = -1;       /* -1=unset (use score 'delay'), >=0=CLI override */

#ifdef __m68k__
static uint8_t *z_bgm_buf = NULL;
static struct iocs_chain2 z_bgm_chain[48]; /* up to ~3 MB ADPCM (~384 sec @ 15.6 kHz) */

static int z_sing_bgm_start(const char *path, int adpcm_mode) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        printf("Warning: failed to open BGM ADPCM %s\n", path);
        return 0;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 3100000L) {
        fclose(fp);
        printf("Warning: invalid BGM size (%ld bytes)\n", sz);
        return 0;
    }
    z_bgm_buf = (uint8_t *)malloc((size_t)sz);
    if (!z_bgm_buf) {
        fclose(fp);
        printf("Warning: not enough RAM for BGM (%ld bytes)\n", sz);
        return 0;
    }
    size_t got = fread(z_bgm_buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (got == 0) { free(z_bgm_buf); z_bgm_buf = NULL; return 0; }

    /* Build Linked-Array-Chain DMA list in 65024-byte chunks */
    size_t off = 0;
    int nc = 0;
    while (off < got && nc < 48) {
        size_t clen = got - off;
        if (clen > 65024) clen = 65024;
        z_bgm_chain[nc].addr = z_bgm_buf + off;
        z_bgm_chain[nc].len  = (unsigned short)clen;
        z_bgm_chain[nc].next = NULL;
        if (nc > 0) z_bgm_chain[nc - 1].next = &z_bgm_chain[nc];
        off += clen;
        nc++;
    }
    if (!g_kvid.active) {
        printf("BGM ADPCM: %s (%lu bytes, %d DMA chunks)\n", path, (unsigned long)got, nc);
    }
    _iocs_adpcmmod(0);
    _iocs_adpcmlot(&z_bgm_chain[0], adpcm_mode);
    return 1;
}

static void z_sing_bgm_stop(void) {
    if (z_bgm_buf) {
        _iocs_adpcmmod(0);
        free(z_bgm_buf);
        z_bgm_buf = NULL;
    }
}
#endif

/* Real-time karaoke color-wipe lyric state */
static uint8_t z_kar_sjis[256];
static uint8_t z_kar_char_off[129]; /* byte offset of each character boundary */
static int     z_kar_nchars = 0;
static int     z_kar_total_notes = 0;
static int     z_kar_sung_notes = 0;
static int     z_kar_active = 0;

static int     z_kar_info_count = 0;
static int     z_kar_title_hide_at = 0;
static int     z_kar_prev_split = 0;
static int     z_kar_wrap_off = 0;
static int     z_kar_pad1 = 0;
static int     z_kar_pad2 = 0;

static int z_kar_calc_pad(int byte_len) {
    int cols = g_kvid.is_256_mode ? 32 : 64;
    int pad = (cols - byte_len) / 2;
    return (pad > 0) ? pad : 0;
}

static void z_kar_clear_title_now(void) {
    if (!g_kvid.active || z_kar_title_hide_at <= 0) return;
    int r_title = g_kvid.is_256_mode ? 6 : 10;
    kvid_tbox_clear_row(r_title);
    kvid_tbox_clear_row(r_title + 1);
    z_kar_title_hide_at = 0;
}

/* Draw a byte slice [from..to) of z_kar_sjis in Yellow (attr=2) using direct IOCS blit */
static void z_kar_blit_range(int attr, int from, int to) {
    if (to <= from) return;
    int r_lyric = g_kvid.is_256_mode ? 14 : 26;
    if (from < z_kar_wrap_off) {
        int e1 = (to < z_kar_wrap_off) ? to : z_kar_wrap_off;
        kvid_put_text(attr, z_kar_pad1 + from, r_lyric, (const char *)(z_kar_sjis + from), e1 - from);
    }
    if (to > z_kar_wrap_off) {
        int s2 = (from > z_kar_wrap_off) ? from : z_kar_wrap_off;
        kvid_put_text(attr, z_kar_pad2 + (s2 - z_kar_wrap_off), r_lyric + 1,
                      (const char *)(z_kar_sjis + s2), to - s2);
    }
}

static void z_kar_tick_10ms(void) {
    if (z_kar_title_hide_at > 0 && z_fm_frames >= z_kar_title_hide_at) {
        z_kar_clear_title_now();
    }
}

/* Japanese kinsoku (line-break) helpers for Shift-JIS captions */
static int z_kar_is_kinsoku_head(const uint8_t *p, int len) {
    if (len == 1) {
        uint8_t c = p[0];
        if (c == '.' || c == ',' || c == '!' || c == '?' ||
            c == ':' || c == ';' || c == ')' || c == ']' || c == '}')
            return 1;
        if (c == 0xA1 || c == 0xA3 || c == 0xA4 || c == 0xA5 ||
            (c >= 0xA7 && c <= 0xB0) || c == 0xDE || c == 0xDF)
            return 1;
        return 0;
    }
    if (len == 2) {
        uint8_t b0 = p[0], b1 = p[1];
        if (b0 == 0x81) {
            if ((b1 >= 0x41 && b1 <= 0x49) || /* 、。，．・：；？！ */
                (b1 >= 0x52 && b1 <= 0x55) || /* ヽヾゝゞ */
                b1 == 0x58 || b1 == 0x5B ||   /* 々ー */
                b1 == 0x6A || b1 == 0x6C || b1 == 0x6E || b1 == 0x70 ||
                b1 == 0x72 || b1 == 0x74 || b1 == 0x76 || b1 == 0x78 ||
                b1 == 0x7A) /* ）〕］｝〉》」』】 */
                return 1;
        } else if (b0 == 0x82) {
            if (b1 == 0x9F || b1 == 0xA1 || b1 == 0xA3 || b1 == 0xA5 ||
                b1 == 0xA7 || b1 == 0xC1 || b1 == 0xE1 || b1 == 0xE3 ||
                b1 == 0xE5 || b1 == 0xEC) /* ぁぃぅぇぉっゃゅょゎ */
                return 1;
        } else if (b0 == 0x83) {
            if (b1 == 0x40 || b1 == 0x42 || b1 == 0x44 || b1 == 0x46 ||
                b1 == 0x48 || b1 == 0x62 || b1 == 0x83 || b1 == 0x85 ||
                b1 == 0x87 || b1 == 0x8E || b1 == 0x95 || b1 == 0x96) /* ァィゥェォッャュョヮヵヶ */
                return 1;
        }
    }
    return 0;
}

static int z_kar_is_kinsoku_tail(const uint8_t *p, int len) {
    if (len == 1) {
        uint8_t c = p[0];
        return (c == '(' || c == '[' || c == '{' || c == 0xA2);
    }
    if (len == 2 && p[0] == 0x81) {
        uint8_t b1 = p[1];
        return (b1 == 0x69 || b1 == 0x6B || b1 == 0x6D || b1 == 0x6F ||
                b1 == 0x71 || b1 == 0x73 || b1 == 0x75 || b1 == 0x77 ||
                b1 == 0x79); /* （〔［｛〈《「『【 */
    }
    return 0;
}

static int z_kar_is_break_after(const uint8_t *p, int len) {
    if (len == 1) {
        uint8_t c = p[0];
        return (c == ' ' || c == ',' || c == '.' || c == '!' || c == '?' ||
                c == 0xA1 || c == 0xA4);
    }
    if (len == 2 && p[0] == 0x81) {
        uint8_t b1 = p[1];
        return (b1 == 0x40 || b1 == 0x41 || b1 == 0x42 || b1 == 0x43 ||
                b1 == 0x44 || b1 == 0x48 || b1 == 0x49); /* 　、。，．？！ */
    }
    return 0;
}

/* Prepare a Shift-JIS lyric buffer from a '> ...' line (converts UTF-8 kana -> SJIS) */
static void z_kar_set_lyric(const char *s, int len, int upcoming_notes) {
    if (z_kar_active) {
        if (!g_kvid.active) {
            /* Finish previous line in full Yellow (Human68k ESC[32m) and advance to next line */
            printf("\r  >> \x1b[32m%s\x1b[0m\n", (const char *)z_kar_sjis);
            fflush(stdout);
        }
        z_kar_active = 0;
    }
    int i = 0, out = 0, nc = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    while (i < len && out < (int)sizeof(z_kar_sjis) - 3 && nc < 128) {
        uint8_t c = (uint8_t)s[i];
        z_kar_char_off[nc++] = (uint8_t)out;
        if (c < 0x80) {
            z_kar_sjis[out++] = c;
            i++;
        } else if (i + 2 < len && (c & 0xF0) == 0xE0 &&
                   (((uint8_t)s[i + 1] & 0xC0) == 0x80) &&
                   (((uint8_t)s[i + 2] & 0xC0) == 0x80)) {
            uint16_t u = (uint16_t)(((uint16_t)(c & 15) << 12) |
                                    ((uint16_t)((uint8_t)s[i + 1] & 63) << 6) |
                                    ((uint8_t)s[i + 2] & 63));
            if (u >= 0x3041 && u <= 0x3093) {
                z_kar_sjis[out++] = 0x82;
                z_kar_sjis[out++] = (uint8_t)(0x9F + (u - 0x3041));
            } else if (u >= 0x30A1 && u <= 0x30DF) {
                z_kar_sjis[out++] = 0x83;
                z_kar_sjis[out++] = (uint8_t)(0x40 + (u - 0x30A1));
            } else if (u >= 0x30E0 && u <= 0x30F4) {
                z_kar_sjis[out++] = 0x83;
                z_kar_sjis[out++] = (uint8_t)(0x80 + (u - 0x30E0));
            } else if (u == 0x30FC) {
                z_kar_sjis[out++] = 0x81; z_kar_sjis[out++] = 0x5B;
            } else if (u == 0x3000) {
                z_kar_sjis[out++] = ' ';
            } else {
                z_kar_sjis[out++] = '?';
            }
            i += 3;
        } else {
            z_kar_sjis[out++] = c;
            if (i + 1 < len) z_kar_sjis[out++] = (uint8_t)s[i + 1];
            i += 2;
        }
    }
    z_kar_char_off[nc] = (uint8_t)out;
    z_kar_sjis[out] = '\0';
    z_kar_nchars = nc;
    z_kar_total_notes = (upcoming_notes > 0) ? upcoming_notes : 1;
    z_kar_sung_notes = 0;
    z_kar_prev_split = 0;
    z_kar_active = (nc > 0);
    if (z_kar_active) {
        if (g_kvid.active) {
            int r_lyric = g_kvid.is_256_mode ? 14 : 26;
            int max_cols = g_kvid.is_256_mode ? 32 : 64;
            if (z_kar_title_hide_at > 0) z_kar_clear_title_now();
            /* Find clean Shift-JIS wrap point <= max_cols with Japanese kinsoku */
            z_kar_wrap_off = out;
            if (out > max_cols) {
                int max_ci = nc, ci, wrap_ci = 0;
                for (ci = nc - 1; ci >= 1; ci--) {
                    if ((int)z_kar_char_off[ci] <= max_cols) {
                        max_ci = ci;
                        break;
                    }
                }
                /* Prefer natural break after punctuation/space if both lines stay balanced */
                for (ci = max_ci; ci >= 1; ci--) {
                    int off1 = (int)z_kar_char_off[ci];
                    if (off1 < max_cols / 3) break;
                    if (out - off1 > max_cols) continue;
                    int po = (int)z_kar_char_off[ci - 1];
                    int pl = off1 - po;
                    int nl = (int)z_kar_char_off[ci + 1] - off1;
                    if (z_kar_is_break_after(z_kar_sjis + po, pl) &&
                        !z_kar_is_kinsoku_head(z_kar_sjis + off1, nl) &&
                        !z_kar_is_kinsoku_tail(z_kar_sjis + po, pl)) {
                        wrap_ci = ci;
                        break;
                    }
                }
                if (wrap_ci == 0) {
                    /* Push-out kinsoku: avoid forbidden head/tail characters at line break */
                    wrap_ci = max_ci;
                    while (wrap_ci > 1) {
                        int off1 = (int)z_kar_char_off[wrap_ci];
                        int nl = (int)z_kar_char_off[wrap_ci + 1] - off1;
                        int po = (int)z_kar_char_off[wrap_ci - 1];
                        int pl = off1 - po;
                        int bad = z_kar_is_kinsoku_head(z_kar_sjis + off1, nl) ||
                                  z_kar_is_kinsoku_tail(z_kar_sjis + po, pl);
                        if (!bad) break;
                        if (out - po > max_cols) break;
                        wrap_ci--;
                    }
                }
                z_kar_wrap_off = (int)z_kar_char_off[wrap_ci];
            }
            z_kar_pad1 = z_kar_calc_pad(z_kar_wrap_off);
            kvid_tbox_set(r_lyric, z_kar_pad1 - 1, z_kar_wrap_off + 2);
            kvid_put_text(3, z_kar_pad1, r_lyric, (const char *)z_kar_sjis, z_kar_wrap_off);
            if (out > z_kar_wrap_off) {
                int len2 = out - z_kar_wrap_off;
                z_kar_pad2 = z_kar_calc_pad(len2);
                kvid_tbox_set(r_lyric + 1, z_kar_pad2 - 1, len2 + 2);
                kvid_put_text(3, z_kar_pad2, r_lyric + 1, (const char *)(z_kar_sjis + z_kar_wrap_off), len2);
            } else {
                z_kar_pad2 = 0;
                kvid_tbox_clear_row(r_lyric + 1);
            }
            g_kvid.skip_next_tick = 1;
        } else {
            printf("  >> \x1b[33m%s\x1b[0m", (const char *)z_kar_sjis);
            fflush(stdout);
        }
    }
}

/* Redraw current karaoke line: incremental 1-2 char Yellow blit in -video mode! */
static void z_kar_advance(void) {
    if (!z_kar_active) return;
    z_kar_sung_notes++;
    int ci = (z_kar_sung_notes * z_kar_nchars + z_kar_total_notes / 2) / z_kar_total_notes;
    if (ci > z_kar_nchars) ci = z_kar_nchars;
    int split = (int)z_kar_char_off[ci];
    if (g_kvid.active) {
        if (split > z_kar_prev_split) {
            z_kar_blit_range(2, z_kar_prev_split, split);
            z_kar_prev_split = split;
        }
    } else {
        printf("\r  >> \x1b[32m");
        if (split > 0) fwrite(z_kar_sjis, 1, (size_t)split, stdout);
        printf("\x1b[33m");
        if (z_kar_sjis[split]) fputs((const char *)(z_kar_sjis + split), stdout);
        printf("\x1b[0m");
        fflush(stdout);
    }
}

static void z_kar_finish(void) {
    if (!z_kar_active) return;
    if (g_kvid.active) {
        int end_off = (int)z_kar_char_off[z_kar_nchars];
        if (end_off > z_kar_prev_split) {
            z_kar_blit_range(2, z_kar_prev_split, end_off);
            z_kar_prev_split = end_off;
        }
    } else {
        printf("\r  >> \x1b[32m%s\x1b[0m\n", (const char *)z_kar_sjis);
        fflush(stdout);
    }
    z_kar_active = 0;
}

/* Print a non-wiped info/title/interlude line ('! ...') in Cyan (Human68k ESC[31m) */
static void z_kar_print_info(const char *s, int len) {
    z_kar_finish();
    int i = 0, out = 0;
    uint8_t buf[256];
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    while (i < len && out < (int)sizeof(buf) - 3) {
        uint8_t c = (uint8_t)s[i];
        if (c < 0x80) {
            buf[out++] = c; i++;
        } else if (i + 2 < len && (c & 0xF0) == 0xE0 &&
                   (((uint8_t)s[i + 1] & 0xC0) == 0x80) &&
                   (((uint8_t)s[i + 2] & 0xC0) == 0x80)) {
            uint16_t u = (uint16_t)(((uint16_t)(c & 15) << 12) |
                                    ((uint16_t)((uint8_t)s[i + 1] & 63) << 6) |
                                    ((uint8_t)s[i + 2] & 63));
            if (u >= 0x3041 && u <= 0x3093) { buf[out++] = 0x82; buf[out++] = (uint8_t)(0x9F + (u - 0x3041)); }
            else if (u >= 0x30A1 && u <= 0x30DF) { buf[out++] = 0x83; buf[out++] = (uint8_t)(0x40 + (u - 0x30A1)); }
            else if (u >= 0x30E0 && u <= 0x30F4) { buf[out++] = 0x83; buf[out++] = (uint8_t)(0x80 + (u - 0x30E0)); }
            else if (u == 0x30FC) { buf[out++] = 0x81; buf[out++] = 0x5B; }
            else if (u == 0x3000) { buf[out++] = ' '; }
            else { buf[out++] = '?'; }
            i += 3;
        } else {
            buf[out++] = c;
            if (i + 1 < len) buf[out++] = (uint8_t)s[i + 1];
            i += 2;
        }
    }
    buf[out] = '\0';
    if (g_kvid.active) {
        int r_title = g_kvid.is_256_mode ? 6 : 10;
        int r_lyric = g_kvid.is_256_mode ? 14 : 26;
        if (out == 0) {
            /* Blank '!' line cleanly clears lyric rows and Plane-2 backdrop */
            kvid_tbox_clear_row(r_lyric);
            kvid_tbox_clear_row(r_lyric + 1);
            return;
        }
        if (g_kvid.is_256_mode && z_kar_info_count == 1 && out > 32) {
            /* Skip long multi-line credits in compact 32-col 256x256 mode */
            z_kar_info_count++;
            return;
        }
        int row = (z_kar_info_count < 2) ? (r_title + z_kar_info_count) : r_lyric;
        if (z_kar_info_count < 2) {
            /* Auto-hide title slightly above center after 3.5 seconds */
            z_kar_title_hide_at = z_fm_frames + 350;
        } else {
            kvid_tbox_clear_row(r_lyric + 1);
        }
        z_kar_info_count++;
        int pad = z_kar_calc_pad(out);
        kvid_tbox_set(row, pad - 1, out + 2);
        kvid_put_text(1, pad, row, (const char *)buf, out);
    } else {
        printf("  \x1b[31m%s\x1b[0m\n", (const char *)buf);
        fflush(stdout);
    }
}

/* Count singing notes before next '>' lyric line or '!' info line */
static int z_kar_count_upcoming_notes(const char * const *lines, int cur_li, const char *cur_p) {
    int count = 0;
    int li;
    for (li = cur_li; lines[li] != NULL; li++) {
        const char *q = (li == cur_li) ? cur_p : lines[li];
        while (*q) {
            while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
            if (!*q) break;
            if (*q == '#' || *q == ';') { while (*q && *q != '\n') q++; continue; }
            if (*q == '>' || *q == '!') return count;
            const char *ts = q;
            int colons = 0;
            while (*q && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n') {
                if (*q == ':') colons++;
                q++;
            }
            if (colons >= 2 && !((ts[0] == 'r' || ts[0] == 'R') && ts[1] == ':')) count++;
        }
    }
    return count;
}

/* Peek next musical event (note or rest) for consonant preroll & phrase-end breath detection.
 * Returns: 1 if next event is a note (with optional c_leaf_out/c_ticks_out/midi_out), 0 if rest/end. */
static int z_sing_peek_next_event(const char * const *lines, int cur_li, const char *cur_p,
                                  int transpose,
                                  const uint8_t **c_leaf_out, int *c_ticks_out, int *midi_out) {
    if (c_leaf_out) *c_leaf_out = NULL;
    if (c_ticks_out) *c_ticks_out = 0;
    if (midi_out) *midi_out = 0;
    int li;
    for (li = cur_li; lines[li] != NULL; li++) {
        const char *q = (li == cur_li) ? cur_p : lines[li];
        while (*q) {
            while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
            if (!*q) break;
            if (*q == '#' || *q == ';' || *q == '>' || *q == '!') {
                while (*q && *q != '\n') q++;
                continue;
            }
            if (*q == '$') return 0; /* spoken dialogue = phrase break */
            char tok[64];
            int tl = 0;
            while (*q && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n' && tl < 63) {
                tok[tl++] = *q++;
            }
            tok[tl] = '\0';
            if (strcmp(tok, "bgm") == 0 || strcmp(tok, "video") == 0 ||
                strcmp(tok, "delay") == 0 || strcmp(tok, "formant") == 0 ||
                strcmp(tok, "pitch") == 0 || strcmp(tok, "breath") == 0) {
                while (*q == ' ' || *q == '\t') q++;
                while (*q && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n') q++;
                continue;
            }
            if (strcmp(tok, "at") == 0) return 0; /* absolute wait = phrase break */
            if (tok[0] == 'w' || tok[0] == 'W') {
                if (tok[1] >= '0' && tok[1] <= '9') return 0; /* explicit wait = phrase break */
            }
            if ((tok[0] == 'r' || tok[0] == 'R') && tok[1] == ':') return 0; /* rest */
            char *at_p = strchr(tok, '@');
            if (at_p) *at_p = '\0';
            int slen = (int)strlen(tok);
            if (slen > 0 && tok[slen - 1] == '!') tok[slen - 1] = '\0';
            char *c1 = strchr(tok, ':');
            if (!c1) continue; /* directive like p/f/v2/tr+1/epiano/male */
            *c1 = '\0';
            char *c2 = strchr(c1 + 1, ':');
            if (!c2) continue;
            *c2 = '\0';
            int midi = z_sing_parse_midi(c1 + 1, NULL);
            if (midi < 24 || midi > 108) return 0;
            midi += transpose;
            if (midi < 36) midi = 36;
            if (midi > 95) midi = 95;
            if (midi_out) *midi_out = midi;
            if (!(tok[0] == '-' && tok[1] == '\0')) {
                uint8_t c_ph = 0, v_ph = 0;
                if (z_sing_syllable_phones(tok, &c_ph, &v_ph) > 0 && c_ph) {
                    const uint8_t *cl = z_select_leaf(4, c_ph, v_ph);
                    int ct = (cl[0] + 2) / 5;
                    if (ct < 4) ct = 4;
                    if (ct > 7) ct = 7;
                    if (c_leaf_out) *c_leaf_out = cl;
                    if (c_ticks_out) *c_ticks_out = ct;
                }
            }
            return 1;
        }
    }
    return 0;
}

/* Spoken dialogue hook during singing: keeps KVID video & karaoke title timers running in 10ms ticks */
static void z_sing_speech_tick_hook(uint32_t elapsed_cs) {
    kvid_poll_sync(elapsed_cs);
    z_kar_tick_10ms();
}

/* Speak a natural Japanese dialogue line via Koyori Zero FM decision tree inside a singing score ($ ...) */
static void z_sing_speak_line(const char *raw_line, int raw_len) {
    static char line_buf[256];
    static char dic_sjis[512];
    static char g2p_utf8[512];
    int s = 0;
    while (s < raw_len && (raw_line[s] == ' ' || raw_line[s] == '\t')) s++;
    int n = raw_len - s;
    if (n <= 0) return;
    if (n > (int)sizeof(line_buf) - 1) n = (int)sizeof(line_buf) - 1;
    memcpy(line_buf, raw_line + s, (size_t)n);
    line_buf[n] = '\0';

    /* Show spoken line in subtitle area (same backdrop as karaoke lyrics) */
    z_kar_set_lyric(line_buf, n, 1);

    const char *src = line_buf;
    if (should_use_awa_g2p(src)) {
        if (g_dic.loaded) {
            dic_preprocess_sjis(src, dic_sjis, (int)sizeof(dic_sjis));
            src = dic_sjis;
        }
        g2p_to_koyori_utf8(src, g2p_utf8, (int)sizeof(g2p_utf8), 1);
        src = g2p_utf8;
    }
    if (!z_parse_text(src)) return;

    int prev_fm_mode = z_fm_mode;
    z_fm_mode = 1;
    z_fm_sub = 0;
    z_fm_v_acc = 0;
    z_fm_n_peak = 0;
    z_fm_vf_peak = 0;
    z_pitch_q4 = 154 * 16;
    z_previous = NULL;
    z_opm_tick_hook = z_sing_speech_tick_hook;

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

    z_opm_tick_hook = NULL;
    z_fm_mode = prev_fm_mode;
    /* Mute voice channels cleanly after dialogue line */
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
    z_kar_advance();
}

/* Soft inhaled breath curve (12 ticks = 120 ms, YM2151 Ch 7 TL) */
static const uint8_t Z_SING_BREATH_CURVE[12] = { 54, 46, 40, 36, 35, 36, 39, 43, 48, 54, 60, 127 };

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

    /* Pre-scan score for header directives: 'bgm <path>', 'video <path>', and 'delay <cs>' */
    static char file_bgm_path[128];
    static char file_video_path[128];
    file_bgm_path[0] = '\0';
    file_video_path[0] = '\0';
    int file_delay_cs = 0;
    {
        int sl;
        for (sl = 0; lines[sl] != NULL; sl++) {
            const char *q = lines[sl];
            while (*q) {
                while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
                if (!*q) break;
                if (*q == '#' || *q == ';' || *q == '>' || *q == '!') {
                    while (*q && *q != '\n') q++;
                    continue;
                }
                if (strncmp(q, "bgm", 3) == 0 && (q[3] == ' ' || q[3] == '\t')) {
                    q += 3;
                    while (*q == ' ' || *q == '\t') q++;
                    int bi = 0;
                    while (*q && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n' && bi < 127) {
                        file_bgm_path[bi++] = *q++;
                    }
                    file_bgm_path[bi] = '\0';
                    continue;
                }
                if (strncmp(q, "video", 5) == 0 && (q[5] == ' ' || q[5] == '\t')) {
                    q += 5;
                    while (*q == ' ' || *q == '\t') q++;
                    int vi = 0;
                    while (*q && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n' && vi < 127) {
                        file_video_path[vi++] = *q++;
                    }
                    file_video_path[vi] = '\0';
                    continue;
                }
                if (strncmp(q, "delay", 5) == 0 && (q[5] == ' ' || q[5] == '\t')) {
                    q += 5;
                    while (*q == ' ' || *q == '\t') q++;
                    int dv = 0;
                    while (*q >= '0' && *q <= '9') { dv = dv * 10 + (*q - '0'); q++; }
                    file_delay_cs = dv;
                    continue;
                }
                while (*q && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n') q++;
            }
        }
    }

    const char *use_video = z_kvid_disabled ? NULL
                          : (z_kvid_path ? z_kvid_path
                          : (file_video_path[0] ? file_video_path : NULL));
    if (use_video && !g_kvid.active) {
        kvid_open(use_video);
    }

    z_kar_info_count = 0;
    z_kar_title_hide_at = 0;
    if (!g_kvid.active) {
        printf("Singing: %s", title);
        if (z_sing_cli_transpose != 0) printf(" (transpose %+d)", z_sing_cli_transpose);
        printf("\n");
    }

    const char *use_bgm = z_sing_bgm_disabled ? NULL
                        : (z_sing_bgm_path ? z_sing_bgm_path
                        : (file_bgm_path[0] ? file_bgm_path : NULL));
    int use_delay = (z_sing_cli_delay_cs >= 0) ? z_sing_cli_delay_cs
                  : (use_bgm ? file_delay_cs : 0);

    int bgm_active = 0;
#ifdef __m68k__
    if (use_bgm) {
        bgm_active = z_sing_bgm_start(use_bgm, z_sing_bgm_adpcm_mode);
    }
#endif
    int ch6_on = (z_sing_ch6_mode > 0) ? 1 : (z_sing_ch6_mode < 0) ? 0 : (!bgm_active);
    z_opm_start();
    if (ch6_on) z_sing_init_accomp(is_koto);
    int pending_delay_cs = use_delay;

    int bpm = 96;
    int tick_rem = 0;
    int transpose = z_sing_cli_transpose;
    int dyn_env = 256;    /* Dynamics: p=165, mp=196, mf=228, f=256, ff=288 */
    z_sing_expr_dyn = dyn_env;
    z_sing_breath_tl = 127;
    int breath_enabled = 1;
    int vib_depth = 12;   /* Vibrato: v0=0, v1=8, v2=12, v3=18 */
    int cur_pitch_q6 = 0;
    const uint8_t *prev_leaf = NULL;
    uint8_t prev_v_ph = Z_PAUSE;
    int vib_phase = 0;
    int notes_sung = 0;
    int preroll_done = 0; /* Consonant ticks already emitted at tail of previous note/rest */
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
        /* Non-wiped info / title / credit / interlude line: "! ..." */
        if (*p == '!') {
            const char *ls = ++p;
            while (*p && *p != '\r' && *p != '\n') p++;
            z_kar_print_info(ls, (int)(p - ls));
            continue;
        }
        /* Spoken dialogue line via Koyori Zero FM decision tree: "$ <text>" */
        if (*p == '$') {
            if (pending_delay_cs > 0) {
                int wt;
                for (wt = 0; wt < pending_delay_cs; wt++) z_sing_tick_10ms(NULL, NULL, 0, 0, 0, 0);
                pending_delay_cs = 0;
            }
            const char *ls = ++p;
            while (*p && *p != '\r' && *p != '\n') p++;
            z_sing_speak_line(ls, (int)(p - ls));
            prev_leaf = NULL;
            preroll_done = 0;
            continue;
        }
        /* Real-time karaoke lyric line: "> ..." */
        if (*p == '>') {
            if (pending_delay_cs > 0) {
                int wt;
                for (wt = 0; wt < pending_delay_cs; wt++) z_sing_tick_10ms(NULL, NULL, 0, 0, 0, 0);
                pending_delay_cs = 0;
            }
            const char *ls = ++p;
            while (*p && *p != '\r' && *p != '\n') p++;
            int upcoming = z_kar_count_upcoming_notes(lines, li, p);
            z_kar_set_lyric(ls, (int)(p - ls), upcoming);
            continue;
        }

        char tok[64];
        int tl = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && tl < 63) {
            tok[tl++] = *p++;
        }
        tok[tl] = '\0';

        /* Skip header directives already pre-scanned ('bgm <path>', 'video <path>', 'delay <cs>') */
        if (strcmp(tok, "bgm") == 0 || strcmp(tok, "video") == 0 || strcmp(tok, "delay") == 0) {
            while (*p == ' ' || *p == '\t') p++;
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
            continue;
        }

        /* Accompaniment voice directive: koto / epiano / bass / bell */
        if (strcmp(tok, "epiano") == 0) { if (ch6_on) z_sing_init_accomp(0); continue; }
        if (strcmp(tok, "koto") == 0)   { if (ch6_on) z_sing_init_accomp(1); continue; }
        if (strcmp(tok, "bass") == 0)   { if (ch6_on) z_sing_init_accomp(2); continue; }
        if (strcmp(tok, "bell") == 0)   { if (ch6_on) z_sing_init_accomp(3); continue; }

        /* Absolute timestamp sync directive: at <cs> (waits until z_fm_frames >= target_cs) */
        if (strcmp(tok, "at") == 0) {
            while (*p == ' ' || *p == '\t') p++;
            int target_cs = 0;
            while (*p >= '0' && *p <= '9') { target_cs = target_cs * 10 + (*p - '0'); p++; }
            if (pending_delay_cs > 0) {
                int wt;
                for (wt = 0; wt < pending_delay_cs; wt++) z_sing_tick_10ms(NULL, NULL, 0, 0, 0, 0);
                pending_delay_cs = 0;
            }
            while (z_fm_frames < target_cs) {
                z_sing_tick_10ms(NULL, NULL, 0, cur_pitch_q6, 0, 0);
            }
            prev_leaf = NULL;
            preroll_done = 0;
            continue;
        }

        /* Exact 10ms-tick wait directive for BGM sync: w<cs> (e.g. w2800 = 28.00s) */
        if ((tok[0] == 'w' || tok[0] == 'W') && tok[1] >= '0' && tok[1] <= '9') {
            int wt = 0, i = 1;
            while (tok[i] >= '0' && tok[i] <= '9') { wt = wt * 10 + (tok[i] - '0'); i++; }
            int t;
            for (t = 0; t < wt; t++) z_sing_tick_10ms(NULL, NULL, 0, cur_pitch_q6, 0, 0);
            prev_leaf = NULL;
            continue;
        }

        /* Voice gender / formant / speech-pitch scaling directives: male / female / formant <pct> / pitch <pct> */
        if (strcmp(tok, "male") == 0)   { z_fm_formant_pct = 80; z_fm_pitch_pct = 55; continue; }
        if (strcmp(tok, "female") == 0) { z_fm_formant_pct = 100; z_fm_pitch_pct = 100; continue; }
        if (strcmp(tok, "formant") == 0) {
            while (*p == ' ' || *p == '\t') p++;
            int fp = 0;
            while (*p >= '0' && *p <= '9') { fp = fp * 10 + (*p - '0'); p++; }
            if (fp >= 50 && fp <= 150) z_fm_formant_pct = fp;
            continue;
        }
        if (strcmp(tok, "pitch") == 0) {
            while (*p == ' ' || *p == '\t') p++;
            int pp = 0;
            while (*p >= '0' && *p <= '9') { pp = pp * 10 + (*p - '0'); p++; }
            if (pp >= 40 && pp <= 150) z_fm_pitch_pct = pp;
            continue;
        }
        if (strcmp(tok, "speed") == 0) {
            while (*p == ' ' || *p == '\t') p++;
            int sp = 0;
            while (*p >= '0' && *p <= '9') { sp = sp * 10 + (*p - '0'); p++; }
            if (sp >= 50 && sp <= 400) z_speed_pct = sp;
            continue;
        }

        /* Breath control directive: breath on / breath off */
        if (strcmp(tok, "breath") == 0) {
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "off", 3) == 0) breath_enabled = 0;
            else if (strncmp(p, "on", 2) == 0) breath_enabled = 1;
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
            continue;
        }

        /* Dynamics directives: p / mp / mf / f / ff */
        if (strcmp(tok, "p") == 0)  { dyn_env = 165; z_sing_expr_dyn = dyn_env; continue; }
        if (strcmp(tok, "mp") == 0) { dyn_env = 196; z_sing_expr_dyn = dyn_env; continue; }
        if (strcmp(tok, "mf") == 0) { dyn_env = 228; z_sing_expr_dyn = dyn_env; continue; }
        if (strcmp(tok, "f") == 0)  { dyn_env = 256; z_sing_expr_dyn = dyn_env; continue; }
        if (strcmp(tok, "ff") == 0) { dyn_env = 288; z_sing_expr_dyn = dyn_env; continue; }

        /* Vibrato depth directives: v0 / v1 / v2 / v3 */
        if (tok[0] == 'v' && tok[1] >= '0' && tok[1] <= '3' && tok[2] == '\0') {
            static const int VDEPTH[4] = { 0, 8, 12, 18 };
            vib_depth = VDEPTH[tok[1] - '0'];
            continue;
        }

        /* Transpose directive: tr+2 / tr-3 / tr0 */
        if (tok[0] == 't' && tok[1] == 'r' && (tok[2] == '+' || tok[2] == '-' || (tok[2] >= '0' && tok[2] <= '9'))) {
            int sign = 1, val = 0, i = 2;
            if (tok[i] == '-') { sign = -1; i++; }
            else if (tok[i] == '+') { i++; }
            while (tok[i] >= '0' && tok[i] <= '9') { val = val * 10 + (tok[i] - '0'); i++; }
            transpose = z_sing_cli_transpose + sign * val;
            continue;
        }

        /* Tempo token: t96 */
        if ((tok[0] == 't' || tok[0] == 'T') && tok[1] >= '0' && tok[1] <= '9') {
            int nb = 0, i = 1;
            while (tok[i] >= '0' && tok[i] <= '9') { nb = nb * 10 + (tok[i] - '0'); i++; }
            if (nb >= 40 && nb <= 480) bpm = nb;
            continue;
        }

        /* Optional accompaniment suffix "@<note>[M|m|7|s|5]" */
        int accomp_midi = 0;
        char accomp_chord = 0;
        char *at_p = strchr(tok, '@');
        if (at_p) {
            *at_p = '\0';
            const char *cend = NULL;
            accomp_midi = z_sing_parse_midi(at_p + 1, &cend);
            if (accomp_midi > 0) {
                accomp_midi += transpose;
                if (cend && (*cend == 'M' || *cend == 'm' || *cend == '7' || *cend == 's' || *cend == '5')) {
                    accomp_chord = *cend;
                }
            }
        }

        /* Optional staccato / sokuon cut suffix "!" */
        int staccato = 0;
        int cur_len = (int)strlen(tok);
        if (cur_len > 0 && tok[cur_len - 1] == '!') {
            staccato = 1;
            tok[cur_len - 1] = '\0';
        }

        /* Rest token: r:4 or R:2 */
        if ((tok[0] == 'r' || tok[0] == 'R') && tok[1] == ':') {
            if (pending_delay_cs > 0) {
                int wt;
                for (wt = 0; wt < pending_delay_cs; wt++) z_sing_tick_10ms(NULL, NULL, 0, 0, 0, 0);
                pending_delay_cs = 0;
            }
            int ticks = z_sing_parse_len_acc(tok + 2, bpm, &tick_rem);
            if (ch6_on && accomp_midi > 0) z_sing_accomp_trigger(accomp_midi, accomp_chord);

            const uint8_t *next_cl = NULL;
            int next_ct = 0, next_midi = 0;
            int next_is_note = z_sing_peek_next_event(lines, li, p, transpose, &next_cl, &next_ct, &next_midi);
            int pre = (next_is_note && next_cl && next_ct >= 4 && ticks >= 8) ? (next_ct - 2) : 0;
            if (pre > 3) pre = 3;
            int silent_ticks = ticks - pre;
            int breath_len = (breath_enabled && next_is_note && silent_ticks >= 25) ? 12 : 0;
            int breath_start = silent_ticks - breath_len;

            int t;
            for (t = 0; t < silent_ticks; t++) {
                if (breath_len > 0 && t >= breath_start) {
                    z_sing_breath_tl = Z_SING_BREATH_CURVE[t - breath_start];
                }
                z_sing_tick_10ms(NULL, NULL, 0, cur_pitch_q6, 0, 0);
            }
            /* Consonant preroll at tail of rest so upcoming vowel lands right on the beat */
            if (pre > 0) {
                const uint8_t *ck = next_cl + 3;
                int pre_q6 = (next_midi << 6) - 64; /* gentle scoop into phrase onset */
                cur_pitch_q6 = pre_q6;
                for (t = 0; t < pre; t++) {
                    int kpos = (t * (KNOTS - 1) * 128) / (next_ct > 1 ? (next_ct - 1) : 1);
                    int kidx = kpos >> 7;
                    if (kidx >= KNOTS - 1) { kidx = KNOTS - 2; kpos = (KNOTS - 1) * 128; }
                    uint8_t mix = (uint8_t)(kpos & 127);
                    z_sing_tick_10ms(ck + kidx * 4, ck + (kidx + 1) * 4, mix, cur_pitch_q6, dyn_env, 1);
                }
                preroll_done = pre;
            } else {
                preroll_done = 0;
            }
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
        if (midi < 24 || midi > 108) continue;
        if (pending_delay_cs > 0) {
            int wt;
            for (wt = 0; wt < pending_delay_cs; wt++) z_sing_tick_10ms(NULL, NULL, 0, 0, 0, 0);
            pending_delay_cs = 0;
        }
        midi += transpose;
        if (midi < 36) midi = 36;
        if (midi > 95) midi = 95;
        int ticks = z_sing_parse_len_acc(c2 + 1, bpm, &tick_rem);
        int target_q6 = midi << 6;
        int is_phrase_head = (prev_leaf == NULL);
        if (cur_pitch_q6 == 0) cur_pitch_q6 = target_q6;

        if (ch6_on && accomp_midi > 0) z_sing_accomp_trigger(accomp_midi, accomp_chord);

        int is_slur = (tok[0] == '-' && tok[1] == '\0' && prev_leaf != NULL);

        /* Natural vocal scoop on phrase head or large upward leap (>= 5 semitones) */
        if (!is_slur && preroll_done == 0) {
            if (is_phrase_head) {
                cur_pitch_q6 = target_q6 - 72; /* ~1.1 semitone scoop-up */
            } else if (target_q6 - cur_pitch_q6 >= 5 * 64) {
                cur_pitch_q6 = target_q6 - 96; /* smooth upward leap approach */
            }
        }

        uint8_t c_ph = 0, v_ph = 0;
        const uint8_t *c_leaf = NULL;
        const uint8_t *v_leaf = NULL;
        int c_ticks = 0;

        if (is_slur) {
            v_leaf = prev_leaf;
            v_ph = prev_v_ph;
        } else {
            int np = z_sing_syllable_phones(tok, &c_ph, &v_ph);
            if (np == 0) { preroll_done = 0; continue; }
            /* Always use voiced vowel /a/ (4) context for sung vowel so i/u never devoice! */
            if (c_ph) {
                c_leaf = z_select_leaf(4, c_ph, v_ph);
                v_leaf = z_select_leaf(4, v_ph, 4);
                c_ticks = (c_leaf[0] + 2) / 5; /* 2ms units -> 10ms ticks */
                if (c_ticks < 4) c_ticks = 4;
                if (c_ticks > 7) c_ticks = 7;
                /* Fast-song consonant compression: keep vowels clear on rapid short notes (<=160ms) */
                if (ticks <= 16) {
                    int c_cap = (ticks >= 12) ? 3 : 2;
                    if (c_ticks > c_cap) c_ticks = c_cap;
                }
                if (c_ticks > (ticks * 2) / 5) c_ticks = (ticks * 2) / 5;
            } else {
                v_leaf = z_select_leaf(4, v_ph, 4);
            }
            prev_leaf = v_leaf;
            prev_v_ph = v_ph;
        }

        int t;
        int c_start = (c_leaf && preroll_done > 0 && preroll_done < c_ticks) ? preroll_done : 0;
        int c_rem = (c_leaf && c_ticks > c_start) ? (c_ticks - c_start) : 0;
        preroll_done = 0;

        /* 1. Remaining consonant onset (after any preroll emitted at previous tail) */
        if (c_leaf && c_rem > 0) {
            const uint8_t *ck = c_leaf + 3;
            for (t = c_start; t < c_ticks; t++) {
                cur_pitch_q6 += (target_q6 - cur_pitch_q6) >> 1;
                int kpos = (t * (KNOTS - 1) * 128) / (c_ticks > 1 ? (c_ticks - 1) : 1);
                int kidx = kpos >> 7;
                if (kidx >= KNOTS - 1) { kidx = KNOTS - 2; kpos = (KNOTS - 1) * 128; }
                uint8_t mix = (uint8_t)(kpos & 127);
                z_sing_tick_10ms(ck + kidx * 4, ck + (kidx + 1) * 4, mix, cur_pitch_q6, dyn_env, 1);
            }
        }

        /* 2. Sustained vowel body with portamento, vibrato, jitter, tail breath, and preroll */
        int v_ticks = ticks - c_rem;
        int gap_ticks = 0;
        if (staccato && v_ticks >= 8) {
            gap_ticks = 2; /* 20 ms crisp sokuon/staccato gap without swallowing short notes */
            v_ticks -= gap_ticks;
        }
        /* Peek next note for consonant preroll (down to 90ms vowels in non-KVID fast songs) */
        const uint8_t *next_cl = NULL;
        int next_ct = 0, next_midi = 0, next_is_note = 1;
        int peek_min = g_kvid.active ? 14 : 9;
        if (!staccato && v_ticks >= peek_min) {
            next_is_note = z_sing_peek_next_event(lines, li, p, transpose, &next_cl, &next_ct, &next_midi);
        }
        int next_pre = 0;
        if (!staccato && next_is_note && next_cl && v_ticks >= peek_min) {
            if (v_ticks >= 14 && next_ct >= 4) {
                next_pre = next_ct - 2;
                if (next_pre > 3) next_pre = 3;
            } else if (next_ct >= 2) {
                next_pre = (next_ct >= 4) ? 2 : 1;
            }
        }
        int v_body = v_ticks - next_pre;
        int airy_tail = (breath_enabled && !staccato && next_pre == 0 &&
                         ((!next_is_note && v_body >= 22) || v_body >= 36)) ? 6 : 0;

        const uint8_t *vk = v_leaf + 3;
        int mid_k = KNOTS / 2;
        for (t = 0; t < v_body; t++) {
            /* Smooth portamento glide (~30-40 ms, faster ~15-20 ms on rapid short notes) */
            cur_pitch_q6 += (target_q6 - cur_pitch_q6) >> (ticks <= 10 ? 1 : 2);
            /* Gentle 5.5 Hz vibrato ramping in after 200 ms + subtle ±2-cent slow jitter */
            int vib = 0;
            if (vib_depth > 0 && t >= 20) {
                int depth = (t < 44) ? ((t - 20) * vib_depth) / 24 : vib_depth;
                vib = (Z_SING_VIB_SIN[vib_phase & 31] * depth) >> 6;
                vib_phase = (vib_phase + 2) & 31; /* ~6 Hz at 100 Hz tick rate */
            } else {
                if (!is_slur && t == 0) vib_phase = 0;
                if (vib_depth > 0 && t >= 6) {
                    /* Very subtle organic pitch micro-drift (~±2 cents) updated every 40ms */
                    vib = Z_SING_VIB_SIN[(t >> 2) & 31] >> 6;
                }
            }

            /* Knot interpolation: 0->mid over first 4 ticks, hold mid */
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

            /* Musical phrasing envelope scaled by dynamics (p..ff) */
            int env = dyn_env;
            int tail_fall = 0;
            if (!is_slur && c_ticks == 0 && t < 2) env = (dyn_env * (160 + t * 48)) >> 8;
            if (airy_tail > 0 && t >= v_body - airy_tail) {
                /* Natural long-note release: gentle decrescendo, tiny pitch fall, airy breath */
                int rem = v_body - 1 - t; /* airy_tail-1 .. 0 */
                int step = airy_tail - rem; /* 1 .. airy_tail */
                env = (dyn_env * (112 + rem * 24)) >> 8;
                tail_fall = -step * 2;
                z_sing_breath_tl = 54 - rem;
            } else if (v_body >= 12 && t >= v_body - 3 && next_pre == 0) {
                env = (dyn_env * (160 + (v_body - 1 - t) * 32)) >> 8;
            }

            z_sing_tick_10ms(ka, kb, mix, cur_pitch_q6 + vib + tail_fall, env, 0);
        }
        /* Consonant preroll for next note borrowed from tail of current vowel (zero timing drift!) */
        if (next_pre > 0) {
            const uint8_t *ck = next_cl + 3;
            int next_q6 = next_midi << 6;
            for (t = 0; t < next_pre; t++) {
                cur_pitch_q6 += (next_q6 - cur_pitch_q6) >> 2;
                int kpos = (t * (KNOTS - 1) * 128) / (next_ct > 1 ? (next_ct - 1) : 1);
                int kidx = kpos >> 7;
                if (kidx >= KNOTS - 1) { kidx = KNOTS - 2; kpos = (KNOTS - 1) * 128; }
                uint8_t mix = (uint8_t)(kpos & 127);
                z_sing_tick_10ms(ck + kidx * 4, ck + (kidx + 1) * 4, mix, cur_pitch_q6, dyn_env, 1);
            }
            preroll_done = next_pre;
        }
        for (t = 0; t < gap_ticks; t++) {
            z_sing_tick_10ms(NULL, NULL, 0, cur_pitch_q6, 0, 0);
        }
        z_kar_advance();
        notes_sung++;
    }
    }

    z_kar_finish();
    /* Gentle final release tail (250 ms) so Ch 6 accompaniment rings out naturally */
    {
        int t;
        for (t = 0; t < 25; t++) z_sing_tick_10ms(NULL, NULL, 0, cur_pitch_q6, 0, 0);
    }
    z_sing_accomp_stop();
    z_opm_stop();
#ifdef __m68k__
    if (bgm_active) {
        while (_iocs_adpcmsns() != 0) {}
        z_sing_bgm_stop();
    }
#endif
    return notes_sung;
}

/* Load a score text file (up to 16 KB, static buffer) and sing it */
static int synthesize_koyori_sing_file_x68k(const char *path) {
    static char score_buf[16384];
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
