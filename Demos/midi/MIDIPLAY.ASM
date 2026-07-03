; MIDIPLAY.ASM - play a C-major scale out the machine's MIDI port.
;
; Writes raw MIDI bytes to SIO-2 card 2, channel B (data 24h, status
; 25h). With that channel wired to cpmemu's `midi:` serial backend
; (see the `midi` profile), the bytes are forwarded to a host MIDI
; synth - so this is the emulated 8080/Z80 "speaking MIDI" to an
; external sound module, the period-correct way.
;
; Build (on CP/M):   ASM MIDIPLAY   then   LOAD MIDIPLAY
; Or just use the pre-built MIDIPLAY.COM.
; Run:   cpmemu --profile midi   then at A>   MIDIPLAY
;
MDATA   EQU     24H         ; SIO2B chB data register
MSTAT   EQU     25H         ; SIO2B chB status (Intel 8251); bit0 = TxRDY
VEL     EQU     64H         ; note velocity (100)
PROG    EQU     50H         ; GM program 80 (0-based) = Lead 1 (square)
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
; Send A as one MIDI byte, waiting for the UART transmitter to be ready.
SENDB:  PUSH    PSW
SB1:    IN      MSTAT
        ANI     1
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
