;------------------------------------------------------------------------------
; SDH.ASM - CP/M Coprocessor Command Handler
;
; Overview:
; This program interfaces with a coprocessor via a specific I/O port under
; CP/M. It sends command codes (SETUP, CONT) to the coprocessor, manages a
; data buffer, and handles responses by invoking appropriate BDOS functions
; (console output, print string, etc.). The code loops, processing
; coprocessor responses until a termination condition is met, providing a
; bridge between CP/M and the hardware.
;
; Usage:
; - Loads at 100h (standard CP/M COM file).
; - Communicates with coprocessor using port 0A1h.
; - Uses BDOS calls for output and string printing.
;------------------------------------------------------------------------------
BDOS    equ 5           ; BDOS entry point
COPROC  equ 0a1h        ; Coprocessor I/O port

; Command codes for coprocessor
SETUP   equ 040h        ; Setup command
CONT    equ 041h        ; Continue command

; BDOS fuction numbers
COUT    equ 2           ; Console output
PRINT   equ 9           ; Print string

; Buffer and pointer definitions
BUF     equ 0080h       ; Default CP/M buffer address
RESULT  equ BUF - 1     ; Location to store result/status and handshake
						; protocol value
PTR     equ BUF - 3     ; Pointer to data buffer for BDOS string
						; operations

		org 100h        ; Standard CP/M program load address

		mvi a, SETUP        ; Load SETUP command into A
		cma                 ; Complement A: protocol requires sending
							; bitwise inverse of command for handshake
							; integrity check
		sta RESULT          ; Store complemented value in RESULT
		cma                 ; Complement A again (restore original)

loop:   out COPROC          ; Send command to coprocessor
	nop
	nop
	nop
		lda RESULT          ; Load result/status from RESULT
		push psw            ; Save A and flags on stack
		ani 07fh            ; Mask off high bit (check for zero)
		jz skip             ; If zero, skip to skip label
		mov c, a            ; Move result to C (for BDOS call)
		lhld PTR            ; Load HL with pointer to buffer
		xchg                ; Exchange HL and DE (DE = buffer pointer)
		cpi PRINT           ; Is command PRINT?
		jz cprint           ; If yes, jump to cprint
		call BDOS           ; Otherwise, call BDOS with function in C
		jmp skip            ; Skip to skip label

; Print string routine (BDOS function 9 expects DE to point to string)
cprint: xchg                ; HL = buffer pointer
ploop:  mov a, m            ; Get byte from memory (HL)
		mov e, a            ; Move to E
		ora a               ; Is it zero (end of string)?
		jz skip             ; If yes, skip
		mvi c, COUT         ; BDOS function 2 (console output)
		push h              ; Save HL
		call BDOS           ; Output character
		pop h               ; Restore HL
		inx h               ; Increment HL (next character)
		jp ploop            ; Repeat if not zero

skip:   sta RESULT          ; Store A in RESULT (update status)
		pop psw             ; Restore A and flags from stack
		mov b, a            ; Copy A to B
		ani 080h            ; Check if high bit is set (coprocessor
							; signals termination if set, exit loop)
		mov a, b            ; Restore original value to A
		jz loop             ; If high bit not set, repeat loop

exit:   ret                 ; Return to CP/M

		end                 ; End of sourceеееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееееее