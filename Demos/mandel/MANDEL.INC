; ====================================================================
;  MANDEL.INC - hardware configuration for MANDEL.COM
;
;  Edit the CARD selection below for your machine, then reassemble:
;       M80 =MANDEL
;       L80 MANDEL,MANDEL/N/E
;
;  MANDEL.MAC itself never needs editing.  See OTHERS.TXT for other
;  S-100 serial cards and how to set their ports.
; ====================================================================

FALSE   EQU     0
TRUE    EQU     NOT FALSE

; ---- Serial card / UART  (set exactly ONE of these TRUE) -----------
ISIO2   EQU     TRUE            ; IMSAI SIO-2     (Intel 8251)   <- default
A2SIO   EQU     FALSE           ; Altair 88-2SIO  (Motorola 6850)

; ---- Channel DATA ports  (status is derived per UART type) ---------
;  UART1 = the console channel data port; /AUX mode rides this.  It is
;          the lowest common denominator and works on the High Nibble
;          8080 emulator / Z80PACK.
;  UART2 = a dedicated channel data port; /SIO mode uses this.  It is
;          a real second channel, not present on HN / Z80PACK.
;  Edit these if your card lives at a non-standard address.
        IF ISIO2
UART1   EQU     02H             ; IMSAI SIO-2 channel A data (status 03H)
UART2   EQU     04H             ; IMSAI SIO-2 channel B data (status 05H)
        ENDIF
        IF A2SIO
UART1   EQU     11H             ; Altair 88-2SIO port 1 data (status 10H)
UART2   EQU     13H             ; Altair 88-2SIO port 2 data (status 12H)
        ENDIF

; ---- /SIO mode: initialise UART2 before plotting? ------------------
;  TRUE  if CP/M never sets up UART2 (usual - the dedicated Tek
;        channel is not the console).  /AUX mode never re-inits UART1
;        (the console), regardless of this.
SIOINIT EQU     TRUE
