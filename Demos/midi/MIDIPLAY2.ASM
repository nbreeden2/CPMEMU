; MIDIPLAY2.ASM - play a C-major scale out the sound card's ON-BOARD
; MIDI port (the 6850 MIDI UART, SOUND_MIDI at B2/B3).
;
; Same tune as MIDIPLAY.ASM, but targets the sound board's built-in
; Motorola 6850 ACIA instead of an SIO-2 channel - the period-correct
; "sound card with a MIDI UART" model. The 6850 differs from the 8251:
;   * status is at the EVEN port (B2), data at the ODD port (B3)
;   * transmit-ready is TDRE = bit 1 (02h), not TxRDY = bit 0
;
; Run:   cpmemu --profile midi2   then at A>   MIDIPLAY2
; (the midi2 profile sets SOUND_MIDI = on, wiring B2/B3 to midi:).
;
MDATA   EQU     0B3H        ; 6850 transmit/receive data register
MSTAT   EQU     0B2H        ; 6850 control/status register
TDRE    EQU     002H        ; status bit 1 = Transmit Data Register Empty
VEL     EQU     064H        ; note velocity (100)
PROG    EQU     050H        ; GM program 80 (0-based) = Lead 1 (square)
;
        ORG     100H
;
        MVI     A,0C0H      ; program change, channel 1
        CALL    SENDB
        MVI     A,PROG
        CALL    SENDB
        LXI     H,KEYS
LOOP:   MOV     A,M         ; next key (0FFH terminates)
        CPI     0FFH
        JZ      DONE
        MOV     B,A         ; save key
        MVI     A,90H       ; note on, channel 1
        CALL    SENDB
        MOV     A,B
        CALL    SENDB
        MVI     A,VEL
        CALL    SENDB
        CALL    DELAY       ; hold the note
        MVI     A,80H       ; note off, channel 1
        CALL    SENDB
        MOV     A,B
        CALL    SENDB
        XRA     A           ; velocity 0
        CALL    SENDB
        INX     H
        JMP     LOOP
DONE:   RET                 ; back to CCP
;
; Send A as one MIDI byte, waiting for the 6850 transmitter to be ready.
SENDB:  PUSH    PSW
SB1:    IN      MSTAT
        ANI     TDRE
        JZ      SB1
        POP     PSW
        OUT     MDATA
        RET
;
; ~0.3 s delay at 4 MHz (50000 iterations * 24 cycles).
DELAY:  PUSH    D
        LXI     D,50000
DL1:    DCX     D
        MOV     A,D
        ORA     E
        JNZ     DL1
        POP     D
        RET
;
KEYS:   DB      60,62,64,65,67,69,71,72   ; C D E F G A B C  (C4..C5)
        DB      0FFH
;
        END
