
IVEC    equ 00038h     ; Interrupt vector for RST7
UNLOCK  equ 0AAh       ; Hardware unlock value

HWOUT   equ 0A0h       ; Hardware unlock/timer port
PRGIO   equ 0FFh       ; Program IO port


	org 100h       ; Standard CP/M program load address

        di             ; Disable interrupts
        mvi a, 0C3h    ; Opcode for JMP instruction
        sta IVEC       ; Store JMP instruction at interrupt vector location
        lxi h, isr     ; Load interrupt service routine address into HL
        shld IVEC+1    ; Store address at interrupt vector location

	mvi a, UNLOCK  ; Load UNLOCK command into A
        out HWOUT      ; Send command to hardware unlock port
        mvi a, 1       ; Load program value into A
        out HWOUT      ; Send program value to hardware unlock port

        ei             ; Enable interrupts

loop:   jmp loop       ; Infinite loop - wait for interrupts


; Interrupt service routine
isr:    push psw        ; Save A and flags on stack
        in PRGIO        ; Load program input value into A
        out PRGIO       ; Send value to program output port
        pop psw         ; Restore A and flags from stack
        ei              ; re-enable interrupts
        ret             ; Return from interrupt

        end             ; End of source code
