CPMEMU - cassette tapes
=======================

This folder holds the tapes of the CUTS cassette interface, the
Processor Technology tape card in the altair-vdm profile. Each tape is a
Solace .SVT file (Jim Battle's Sol Virtual Tape format, plain text).

At the MON> prompt:

  TAPE                    both units: tape, position, motor, PLAY or REC
  TAPE 1 NEW mytape       a new blank tape here, mytape.svt, in unit 1
  TAPE 1 LOAD mytape      put a tape from this folder in unit 1
  TAPE 1 RECORD           press REC (TAPE 1 PLAY lets it go again)
  TAPE 1 REWIND           wind back to the start (TAPE 1 POS 12.5 to a time)
  TAPE 1 EJECT            take the tape out

In CUTER, SAVE NAME 1000 1FFF writes memory to tape 1, GET NAME reads
it back, CAT lists the files on a tape, and SET TAPE 1 picks 300 bps
(SET TAPE 0 = 1200). Ctrl-@ stops a tape command. A tape recorded on is
written back to its file when it is ejected, replaced, or cpmemu exits.

Processor Technology's own tapes (BASIC/5, Extended BASIC, the assembler,
games) are kept as .SVT files in the Sol-20 archive's Virtual Media page,
www.sol20.org. They are not shipped here; put the .svt files in this
folder and LOAD them. Programs written for the Sol that read its keyboard
or screen ports directly will not see this machine's keyboard or VDM.
