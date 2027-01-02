; =============================================================================
; koyorid_demo.s - SHARP AS.X / HAS.X full MC68000 assembly sample for koyorid.x
;
; SPDX-License-Identifier: Apache-2.0
;
; Assemble & link on X68000 (Human68k):
;   HAS.X koyorid_demo.s          (or: AS.X koyorid_demo.s)
;   HLK.X koyorid_demo.o          (or: LK.X koyorid_demo.o)
;
; Run (after installing koyorid.x):
;   koyorid.x
;   koyorid_demo.x
;
; Calling convention (default TRAP #6, change TRAP_NO if installed with -trap):
;   Signature "KOYORID\0" sits 8 bytes before the TRAP handler entry.
;   d0.w = function:
;     0 = VERSION   -> d0 = (major << 8) | minor (0x0100 = v1.0)
;     1 = SPEAK     -> a1 = NUL-terminated text (Shift-JIS / Romaji) -> queued frames
;     2 = STOP      -> stop playback & clear queue -> 0
;     3 = STATUS    -> queued frames remaining (0 = idle, 10ms/frame)
;     4 = SET_VOICE -> d1 = formant% (50..150, 0=keep, -1=male, -2=female),
;                      d2 = pitch%   (40..150, 0=keep) -> (fmt << 16) | pitch
;     5 = GET_UTTS  -> total utterances spoken
;     6 = GET_VOICE -> (formant_pct << 16) | pitch_pct
;   d1-d7 / a0-a6 are preserved across the TRAP call.
; =============================================================================

TRAP_NO         equ     6               ; default TRAP #6 (vector $26 = $0098)
TRAP_VEC_ADDR   equ     $000080+(TRAP_NO*4)

KOYORID_VER     equ     0
KOYORID_SPEAK   equ     1
KOYORID_STOP    equ     2
KOYORID_STATUS  equ     3
KOYORID_VOICE   equ     4

_IOCS_B_LPEEK   equ     $82
_DOS_PRINT      equ     $ff09
_DOS_EXIT       equ     $ff00
_DOS_EXIT2      equ     $ff4c

        .text
        .even

start:
        ; ---------------------------------------------------------------------
        ; 1. Check resident signature "KOYORID\0" at (vec[TRAP #6] - 8)
        ; ---------------------------------------------------------------------
        lea     TRAP_VEC_ADDR,a1
        move.l  #_IOCS_B_LPEEK,d0
        trap    #15                     ; d0 = TRAP #6 handler address
        cmp.l   #$00008000,d0
        bcs.s   not_found
        cmp.l   #$00C00000,d0
        bcc.s   not_found
        btst    #0,d0
        bne.s   not_found

        movea.l d0,a2
        lea     -8(a2),a1
        move.l  #_IOCS_B_LPEEK,d0
        trap    #15
        cmp.l   #$4B4F594F,d0           ; 'KOYO'
        bne.s   not_found

        lea     -4(a2),a1
        move.l  #_IOCS_B_LPEEK,d0
        trap    #15
        cmp.l   #$52494400,d0           ; 'RID',0
        bne.s   not_found

        ; ---------------------------------------------------------------------
        ; 2. Print banner & speak female voice via TRAP #6
        ; ---------------------------------------------------------------------
        pea     msg_found(pc)
        .dc.w   _DOS_PRINT
        addq.l  #4,sp

        moveq   #KOYORID_VOICE,d0
        moveq   #-2,d1                  ; -2 = female preset (100% / 100%)
        moveq   #0,d2
        trap    #TRAP_NO

        moveq   #KOYORID_SPEAK,d0
        lea     speech_1(pc),a1
        trap    #TRAP_NO

        ; ---------------------------------------------------------------------
        ; 3. Switch to male voice & queue second utterance
        ; ---------------------------------------------------------------------
        moveq   #KOYORID_VOICE,d0
        moveq   #-1,d1                  ; -1 = male preset (80% / 55%)
        moveq   #0,d2
        trap    #TRAP_NO

        moveq   #KOYORID_SPEAK,d0
        lea     speech_2(pc),a1
        trap    #TRAP_NO

        ; Restore female voice preset for subsequent callers
        moveq   #KOYORID_VOICE,d0
        moveq   #-2,d1
        moveq   #0,d2
        trap    #TRAP_NO

        ; ---------------------------------------------------------------------
        ; 4. Wait until background Timer-B playback completes (STATUS == 0)
        ; ---------------------------------------------------------------------
        pea     msg_wait(pc)
        .dc.w   _DOS_PRINT
        addq.l  #4,sp

wait_loop:
        moveq   #KOYORID_STATUS,d0
        trap    #TRAP_NO
        tst.l   d0
        bne.s   wait_loop

        pea     msg_done(pc)
        .dc.w   _DOS_PRINT
        addq.l  #4,sp

        .dc.w   _DOS_EXIT

not_found:
        pea     msg_notfound(pc)
        .dc.w   _DOS_PRINT
        addq.l  #4,sp
        move.w  #1,-(sp)
        .dc.w   _DOS_EXIT2

; =============================================================================
; Read-only strings (kept in .text so (pc)-relative addressing works on AS.X)
; =============================================================================
        .even

msg_found:
        .dc.b   'koyorid.x detected on TRAP #6!',13,10,0
msg_wait:
        .dc.b   'Speaking in background via YM2151 Timer-B...',0
msg_done:
        .dc.b   ' done!',13,10,0
msg_notfound:
        .dc.b   'koyorid.x is not resident on TRAP #6. Run koyorid.x first.',13,10,0

; Tip: Generate Shift-JIS / kana+accent strings with:
;   koyorid.x -g2p -dicfile DIC_MEGA.DAT <Japanese text>
speech_1:
        .dc.b   'konnichiwa, asenbura kara shabette imasu.',0
speech_2:
        .dc.b   'dansei koe mo, torappu roku de kantan desu.',0

        .end    start
