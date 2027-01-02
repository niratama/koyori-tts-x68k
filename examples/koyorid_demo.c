/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * koyorid_demo.c - Minimal example calling resident koyorid.x via TRAP API
 */
#include <stdio.h>
#include "../src/koyorid_api.h"

int main(void) {
    int trap = koyorid_init();
    if (trap < 0) {
        printf("koyorid.x TRAP API not found. Run koyorid.x first.\n");
        return 1;
    }
    uint32_t ver = koyorid_version();
    printf("Found koyorid.x on TRAP #%d (API v%u.%u)\n",
           trap, (unsigned)(ver >> 8), (unsigned)(ver & 0xFF));

    koyorid_set_female();
    uint32_t q1 = koyorid_speak("konnichiwa, koyorid trappu e^piai desu.");
    printf("Queued female speech: %lu frames (~%lu ms)\n", (unsigned long)q1, (unsigned long)(q1 * 10));

    koyorid_set_male();
    uint32_t q2 = koyorid_speak("dansei koe mo, onaji yoni shaberemasu.");
    printf("Queued male speech:   %lu frames (~%lu ms)\n", (unsigned long)q2, (unsigned long)(q2 * 10));
    koyorid_set_female();

    printf("Waiting for background playback...");
    fflush(stdout);
    while (koyorid_status() > 0) {
        /* App stays free to do work while Timer-B drives YM2151 */
    }
    printf(" done! (total utterances=%lu)\n", (unsigned long)koyorid_get_utts());
    return 0;
}
