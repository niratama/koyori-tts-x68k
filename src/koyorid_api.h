/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * koyorid_api.h - Single-header C client API for koyorid.x (Human68k Resident FM TTS)
 *
 * Usage in any X68000 C program (m68k-xelf-gcc):
 *   #include "koyorid_api.h"
 *
 *   if (koyorid_init() >= 0) {
 *       koyorid_speak("こんにちは、こよりです。"); // Shift-JIS / UTF-8 / Romaji
 *       while (koyorid_status() > 0) { ... }      // optional wait (10ms/frame)
 *   }
 *
 * Calling convention (TRAP #0..#7, default TRAP #6):
 *   Signature "KOYORID\0" sits 8 bytes before the TRAP handler entry.
 *   d0.w = function:
 *     0x00 VERSION   -> d0 = (major << 8) | minor  (0x0100 = API v1.0)
 *     0x01 SPEAK     -> a1 = NUL-terminated text; returns queued frames
 *     0x02 STOP      -> stop & flush queue; returns 0
 *     0x03 STATUS    -> returns queued frames (0 = idle, >0 = speaking, 10ms/frame)
 *     0x04 SET_VOICE -> d1 = formant% (50..150, 0=keep, -1=male, -2=female),
 *                       d2 = pitch%   (40..150, 0=keep); returns (fmt<<16)|pitch
 *     0x05 GET_UTTS  -> returns total utterances spoken
 *     0x06 GET_VOICE -> returns (formant_pct << 16) | pitch_pct
 *   d1-d7 / a0-a6 are preserved across the TRAP call.
 */
#ifndef KOYORID_API_H
#define KOYORID_API_H

#include <stdint.h>

#ifdef __m68k__
#include <x68k/iocs.h>

#define KOYORID_FN_VERSION   0x00U
#define KOYORID_FN_SPEAK     0x01U
#define KOYORID_FN_STOP      0x02U
#define KOYORID_FN_STATUS    0x03U
#define KOYORID_FN_SET_VOICE 0x04U
#define KOYORID_FN_GET_UTTS  0x05U
#define KOYORID_FN_GET_VOICE 0x06U

static int g_koyorid_trap_no = -1;

static int koyorid_check_trap(int trap_no) {
    if (trap_no < 0 || trap_no > 7) return 0;
    uint32_t addr = (uint32_t)_iocs_b_lpeek((const void *)(0x80UL + (uint32_t)trap_no * 4UL));
    if (addr < 0x008000UL || addr >= 0xC00000UL || (addr & 1UL)) return 0;
    uint32_t sig0 = (uint32_t)_iocs_b_lpeek((const void *)(addr - 8UL));
    uint32_t sig1 = (uint32_t)_iocs_b_lpeek((const void *)(addr - 4UL));
    return (sig0 == 0x4B4F594FUL && sig1 == 0x52494400UL); /* "KOYORID\0" */
}

/* Auto-detect resident koyorid.x TRAP number (prefers #6, then scans #0..#7). Returns 0..7 or -1. */
static int koyorid_init(void) {
    if (koyorid_check_trap(6)) { g_koyorid_trap_no = 6; return 6; }
    int t;
    for (t = 0; t <= 7; t++) {
        if (t != 6 && koyorid_check_trap(t)) { g_koyorid_trap_no = t; return t; }
    }
    g_koyorid_trap_no = -1;
    return -1;
}

static uint32_t koyorid_trap_call(uint32_t fn, const char *str_a1, int32_t arg1, int32_t arg2) {
    if (g_koyorid_trap_no < 0 && koyorid_init() < 0) return 0xFFFFFFFFUL;
    register uint32_t r_d0 __asm__("d0") = fn;
    register int32_t  r_d1 __asm__("d1") = arg1;
    register int32_t  r_d2 __asm__("d2") = arg2;
    register const char *r_a1 __asm__("a1") = str_a1;
    switch (g_koyorid_trap_no) {
        case 0: __asm__ volatile ("trap #0" : "+d"(r_d0) : "d"(r_d1), "d"(r_d2), "a"(r_a1) : "cc", "memory"); break;
        case 1: __asm__ volatile ("trap #1" : "+d"(r_d0) : "d"(r_d1), "d"(r_d2), "a"(r_a1) : "cc", "memory"); break;
        case 2: __asm__ volatile ("trap #2" : "+d"(r_d0) : "d"(r_d1), "d"(r_d2), "a"(r_a1) : "cc", "memory"); break;
        case 3: __asm__ volatile ("trap #3" : "+d"(r_d0) : "d"(r_d1), "d"(r_d2), "a"(r_a1) : "cc", "memory"); break;
        case 4: __asm__ volatile ("trap #4" : "+d"(r_d0) : "d"(r_d1), "d"(r_d2), "a"(r_a1) : "cc", "memory"); break;
        case 5: __asm__ volatile ("trap #5" : "+d"(r_d0) : "d"(r_d1), "d"(r_d2), "a"(r_a1) : "cc", "memory"); break;
        case 6: __asm__ volatile ("trap #6" : "+d"(r_d0) : "d"(r_d1), "d"(r_d2), "a"(r_a1) : "cc", "memory"); break;
        case 7: __asm__ volatile ("trap #7" : "+d"(r_d0) : "d"(r_d1), "d"(r_d2), "a"(r_a1) : "cc", "memory"); break;
        default: return 0xFFFFFFFFUL;
    }
    return r_d0;
}

static inline uint32_t koyorid_version(void)                        { return koyorid_trap_call(KOYORID_FN_VERSION,   0, 0, 0); }
static inline uint32_t koyorid_speak(const char *text)              { return koyorid_trap_call(KOYORID_FN_SPEAK,     text, 0, 0); }
static inline uint32_t koyorid_stop(void)                           { return koyorid_trap_call(KOYORID_FN_STOP,      0, 0, 0); }
static inline uint32_t koyorid_status(void)                         { return koyorid_trap_call(KOYORID_FN_STATUS,    0, 0, 0); }
static inline uint32_t koyorid_set_voice(int fmt_pct, int pit_pct)  { return koyorid_trap_call(KOYORID_FN_SET_VOICE, 0, fmt_pct, pit_pct); }
static inline uint32_t koyorid_set_male(void)                       { return koyorid_trap_call(KOYORID_FN_SET_VOICE, 0, -1, 0); }
static inline uint32_t koyorid_set_female(void)                     { return koyorid_trap_call(KOYORID_FN_SET_VOICE, 0, -2, 0); }
static inline uint32_t koyorid_get_utts(void)                       { return koyorid_trap_call(KOYORID_FN_GET_UTTS,  0, 0, 0); }
static inline uint32_t koyorid_get_voice(void)                      { return koyorid_trap_call(KOYORID_FN_GET_VOICE, 0, 0, 0); }

#endif /* __m68k__ */
#endif /* KOYORID_API_H */
