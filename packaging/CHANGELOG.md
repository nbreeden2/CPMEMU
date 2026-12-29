CPMEMU changelog
================

Newest first.

## 2.02 - not released yet

  - rom/viofm1.hex, the IMSAI VIO firmware, is now plain Intel HEX. The
    copy shipped since 1.0 began with an assembler symbol table and
    could not be loaded.
  - IMSAI VIO card (VIO_CARD.md): VIO = on fits the
    board's screen memory at F000 and its firmware at F800; VIO_BASE and
    VIO_ROM set them. A ROM = image inside the VIO's addresses (MEMON/80
    at F800) stops cpmemu with a message: a VIO machine boots from
    mpu-a-rom.hex at D800. The new vio-display window shows the screen
    (VIO_HOST, VIO_PORT_TCP, VIO_AUTOSTART); F2 changes its colour, F3
    switches scanlines. The new serial backend vio: (usually
    SIO2_CHB = vio:) is the VIO keyboard: keys typed in the vio-display
    window, and keys typed at the cpmemu console while the program is
    reading that channel.
  - New profile imsai-vio: an IMSAI 8080 with the VIO, booting from the
    MPU-A ROM at D800 to a 54K CP/M that uses the VIO window as its
    console, with the IMSAI front panel. Its disks, in disks\FIF\VIO,
    are z80pack's VIO disks as they come: A: CP/M, B: games (PACMAN,
    ALIENS, CRAWL ...), C: VBASIC and its games, D: IMDOS 2.02.
    LICENSES\IMSAI.txt (new) says what is IMSAI's and where the disks
    come from.
  - Processor Technology VDM-1 card (VDM1_CARD.md):
    VDM = on fits the board's 1K screen memory at CC00 (VDM_BASE) and
    its port at C8 (VDM_PORT; the board answers C8-CB). The port takes
    the scroll byte and reads the two status bits, STATUS (0.375 s
    after each OUT) and SCAN ADVANCE. VDM_VIDEO, VDM_CURSOR and
    VDM_CONTROL stand for the board's switches, VDM_CHARSET for its
    character ROM (6574, 6575 or 6576). The new vdm-display window
    shows the screen (VDM_HOST, VDM_PORT_TCP, VDM_AUTOSTART), with the
    window shade, the cursor and its blink, and CR/VT blanking as the
    switches set them; F2 changes its colour, F3 switches scanlines.
    Its three character sets were read from Motorola's data sheet;
    LICENSES\VDM.txt (new) says where they come from. MON> LOG VDM
    shows vdm-display's log.
  - The VDM card's parallel keyboard (VDM_KBD, on with the card;
    VDM_KBD_PORT, default 04: status 04, data 05), as z80pack has it:
    keys typed in the vdm-display window and keys typed at the cpmemu
    console. The cursor keys send CUTER's codes (^W ^Z ^A ^S, Home ^N).
    With the keyboard fitted, cpmemu does not fit its default console,
    whose ports 02-05 would sit on 04/05; SIO_BACKEND keeps it.
  - Tarbell 1011D floppy controller (TARBELL, ports F8-FC; TARBELL_BASE),
    single-density 8-inch .dsk images in TARBELL_DISKS_DIR on
    TARBELL_DRIVE_A..D. Its 32-byte boot ROM shows at 0000 after
    power-on and reset until the CPU reads above 001F (TARBELL_ROM = off
    leaves it out). With the ROM fitted, RESET starts at 0000, not at
    AUTOSTART, so RESET then GO at MON> boots from the disk. MON> TARBELL
    (TAR) lists, mounts and unmounts drives and keeps the mounts in
    TARBELL.disks.cnf. It is the fourth disk controller that cannot be on
    with the others (FIF, DCDD, CFDC).
  - New profiles altair-vdm and altair-vdm14, z80pack's VDM machines: an
    Altair 8800 with the VDM-1, its keyboard and the Tarbell. altair-vdm
    has CUTER in ROM at C000 (rom\cuter-vdm.hex, new) and starts at its
    > prompt; RESET and GO at MON> boot 48K CP/M 2.2, which uses the VDM
    window as its console. altair-vdm14 has no CUTER and boots CP/M 1.4
    by itself. Their disks, in disks\TARBELL, are z80pack's as they
    come: CP/M 2.2, CP/M 1.4, and vdm-stuff (LIFE, PONG, TARGET, CHASE,
    DEFLECT ...). LICENSES\PROCTECH.txt (new) says where CUTER and the
    disks come from.
  - Processor Technology CUTS cassette interface (CUTS, CUTS_PORT,
    factory FA): two tape units, 1200 and 300 bps, tapes as Solace .SVT
    files in the new tapes folder (CUTS_TAPES; CUTS_TAPE1/2 load one at
    start). The tape moves at its real speed in emulated time;
    CUTS_SPEED = fast hands over each byte at once. MON> TAPE (TAP)
    loads, makes, winds and ejects tapes and presses PLAY or REC, and the
    control port has tape.state, tape.load, tape.new, tape.eject,
    tape.rewind, tape.pos, tape.play and tape.record. A tape recorded on
    is written back to its file when it is ejected or replaced, in a
    snapshot and at exit. altair-vdm has the CUTS at 06/07 and CUTER
    built for it (rom\cuter-vdm.hex, with its source cuter-vdm.asm), so
    CUTER's SAVE, GET, XEQ and CAT work.
  - altair-vdm and altair-vdm14 also fit the graphical Altair front
    panel and the Cromemco Dazzler, for KSCOPE (a kaleidoscope) on
    drive A. VDM_KBD_BACKSPACE = del (new) makes the VDM keyboard's
    Backspace send DEL; altair-vdm14 sets it, as CP/M 1.4 erases only
    with DEL. Both profiles run at 4 MHz (CPU_SPEED = 4).
  - The control port has vio.state: the VIO's screen memory, its
    mode latch and the firmware's cursor.
  - The control port has vdm.state: the VDM's screen memory, its
    scroll byte and its switches.
  - docs\VDM1_CARD.md (new) and a VDM-1 section in GUIDE.md section 7.
  - docs\VIO_CARD.md (new) and a VIO section in GUIDE.md section 7. The
    profile editor lists the VIO with the graphics cards. MON> LOG VIO
    shows vio-display's log.

## 2.01 - 2026-12-26

Documents only; the programs and disks are the same as in 2.00.
  - LICENSES/CROMEMCO.txt (new): what in the package is Cromemco's
    (the RDOS, MBC and Z-1 ROMs; the CDOS, Cromix, Dazzler and SDI
    disks; the programs in hd-SDI users 2-7), and how to ask for
    something to be removed.
  - The imsai-sdi welcome text names users 2-7 of drive I: (Cromemco's
    CDOS SDI software) and how to start: USER 4, TYPE READ.ME.
  - SDI_CARD.md (section on the disks) and Demos/SDI-PXS/README.md list
    users 2-7 of hd-SDI.

## 2.00 - 2026-12-26

Version numbers
  From 2.00 on, versions have two digits after the point: 2.00, 2.01,
  2.02 and so on, so they read and sort in order (1.10 would have
  looked like 1.1). The releases before this one, 1.0 to 1.9, keep
  their numbers.

Cromemco's CDOS SDI software under CP/M (hd-SDI users 2-7)
  The Cromemco programs for the SDI were written for CDOS. They now
  run under CP/M 2.2 on the imsai-sdi profile's drive I:, one user
  area each, and every area has a READ.ME (TYPE READ.ME):
  - user 2: the FORTRAN demos MATH, HIROTL and WEATHER; A:QSUB DEMO
    runs all three.
  - user 3: MCAL (Colour Map calibration) and CMAPGEN.
  - user 4: Cromemco 16K Extended BASIC with the SDI graphics package
    (SDIBAS) and its examples: ENTER "SDIDEMO.ASC", then RUN. BASIC.COM
    has one byte changed so Backspace deletes a character, as well as
    DEL; underscore (_) is now an ordinary character.
  - user 5: PIXSAVE, and PIXLOAD (see below).
  - user 6: CDOSX and its source.
  - user 7: the SDI Graphics Package REL libraries, CNVFNT and
    Cromemco's DOCUMENT.DOC.
  DIGISIGN is not included: it reads the keyboard from a Cromemco
  TU-ART, which the IMSAI doesn't have.

CDOSX (new, Z80)
  CDOSX gives CP/M the CDOS system calls these programs use. Run it
  once: it stays in memory below the CCP until a cold boot. CDOSX on
  its own says whether it is installed, CDOSX OFF removes it, and
  /T, /A and /D trace the calls programs make (/N stops tracing).
  QSUB won't run while CDOSX is in memory, because both take over
  the warm boot: CDOSX OFF first. Source in Demos/SDI-CDOS.

PIXLOAD for CP/M (new, Z80)
  Cromemco's PIXLOAD needs a TU-ART timer, so it can't run on the
  IMSAI. This PIXLOAD takes its place: it loads .PXS pictures with
  PXSHOW's decoder and accepts Cromemco's options (PIXLOAD /H lists
  them), including the /0RV that PIXSAVE uses to check and name the
  picture it has saved. Source in Demos/SDI-CDOS.

## 1.9 - 2026-12-23

Cromemco SDI pictures (see PXS_TOOLS.md)
  Cromemco's PIXLOAD and PRESENT show .PXS pictures under CDOS only.
  Two new programs bring them to CP/M and to the PC:
  - PXSHOW.COM (Z80, CP/M 2.2 or CDOS) shows a .PXS picture on the
    SDI: PXSHOW NORMAN. With a wildcard (PXSHOW *.PXS) or a list file
    (PXSHOW SHOW.LST, PRESENT's format) it gives a slide show: SPACE
    or RETURN for the next picture, BACKSPACE for the one before, ESC
    to stop; /Dn changes pictures every n seconds and /L loops. With
    two 48KTP boards the next picture is loaded while you look at
    this one, so the change is instant. Source and notes in
    Demos/SDI-PXS.
  - pxsconv (pxsconv.exe on Windows, pxsconv on Linux) turns a JPEG,
    PNG, BMP or GIF into a .PXS: 378x241 in 16 colours, or 756x482 in
    two; fit, fill or stretch; three kinds of dithering; your own
    Colour Map. pxsconv -d turns a .PXS back into a PNG. See
    pxsconv/README.md and SDI_CARD.md section 10.
  - New profile imsai-sdi: the IMSAI with the SDI, two 48KTP boards
    and the APU, under CP/M 2.2. Drive I: is the new hd-SDI disk:
    user 0 has PXSHOW, our nine pictures, Cromemco's four and three
    slide lists; user 1 has PXSHOW's source with M80 and L80; user 15
    has 52 vintage Christmas cards (USER 15, then PXSHOW XMAS.LST /D8
    /L). Drives B and D hold SDI Tetris and SDI-Mandel.
  - cromemco-sdi: drive B is a new disk with PXSHOW and the pictures.
  - cdos-sdi: PXSHOW is on drive C, so C:PXSHOW SHOW.LST runs
    Cromemco's slide show with instant changes.
  - The Christmas cards are public domain, from
    publicdomainpictures.net; LICENSES/PICTURES.txt says where every
    picture came from.
  - New tests: cpmemu/tests/sdi/pxshow_check.py (PXSHOW under CP/M and
    CDOS) and four PXSHOW cases in sdipic.py.

Christmas profile and Christmas music
  - New profile Christmas (Christmas.bat, ./Christmas.sh): GameNight's
    machine with the hd-SDI disk as drive I:, so the 52 Christmas cards
    are in user 15, and the sound card holds the new ChristmasMusic
    cartridge: ten carols and songs, from Deck the Halls and Silent
    Night to We Wish You a Merry Christmas (public domain MIDI files
    from www.westnet.com/Holiday/midi; list and credit in
    LICENSES/MUSIC.txt). At MON>, OUTP B0 40 plays them all in turn,
    OUTP B0 30 to 39 plays one on a loop and OUTP B0 00 stops the
    music; the welcome text says how to start the slide show. (Linux: no sound player yet, so the cards without music.)
  - Sound card: PLAY ALL. OUT B0h,4n plays every song in the cartridge
    in order from song n, each once, and goes round again after the
    last, until STOP; the port reads 5n while song n plays. Bytes 50-7F
    are still ignored. See SOUND_CARD.md section 2. New test
    cpmemu/tests/sound/playall_check.py (silent; also run by ctest).
  - sound-player: a MIDI file that already uses several channels is
    played as it is. Before, every .mid was rewritten for the Game Boy
    Korobeiniki, which turned ordinary MIDI files into one instrument
    and lost their drums. The tetris cartridge sounds as before.
  - sound-player no longer ends with a ConnectionAbortedError traceback
    in logs/sound-player.log when cpmemu exits.

## 1.8 - 2026-12-20

Cromemco SDI: now matches Cromemco's manual (see SDI_CONFORMANCE.md)
  An outside tester found that our SDI and our SDI programs agreed with
  each other but not with the SDI Graphics Interface Manual. Cromemco's
  own 1980 demo WEATHER, from their SDI disks, confirmed it. Five things
  were wrong in the emulator and in sdi-display:
  - Pixel order: in nybble mode the low nybble (D3-D0) is the left
    pixel and the high nybble the right one (manual p. 32). It was the
    other way round.
  - Status port 82h: VG, VS, HG, ODD are bits 7, 6, 5, 4 (VG = 80h,
    VS = 40h). They were in the low four bits, in the reverse order.
  - 12K modes: 3 control columns, as in 48K, and 92 picture columns, so
    12K nybble is 184x121 and 12K bit-mapped is 368x242 (manual
    pp. 16-17). It was 2 control columns and 94 picture columns.
  - 48KTP: while a 48KTP page is banked in, 0000-3FFF is bank 0's
    memory, also with Cromemco banking on (manual pp. 34, 57-58).
  - Dual resolution: the 8-column strips are counted from the start of
    the buffer, so the first strip has only picture columns 3-7
    (manual p. 33). They were counted from the first picture column.
  Our own SDI programs were written against the old behaviour and are
  fixed and rebuilt: SDI Tetris (12K and 48KTP; the 12K one now uses
  the whole 184x121 screen), SDIMAND, KSCOPE, SDILIB and the SDI ports
  in SDI-PROGRAMS (DOODLE, LIFE, 4DTICTAC, DAZCHESS, SPACEWAR and the
  rest), and the test programs in cpmemu/tests/sdi.
  - A snapshot saved with 1.7 or earlier that holds an SDI program
    will look scrambled in 1.8: the old program is in the snapshot.
    Run the program again from its disk.
  - New profile cdos-sdi: Cromemco CDOS 2.58 with the SDI and two 48KTP
    boards, and three disks made from Cromemco's own SDI floppies. Drive
    A has the 1980 demos WEATHER, MATH and HIROTL (BATCH DEMO runs all
    three); drive B has PIXLOAD with four pictures and SDI BASIC, with
    two short files of ours, SDIDEMO.ASC and the slide list SHOW.LST;
    drive C has MCAL (monitor calibration patterns), PRESENT (slide
    shows), CNVFNT, the C and FORTRAN graphics libraries and Cromemco's
    DOCUMENT.DOC. The welcome text lists the commands. Cromemco's FONT
    editor is a Cromix program, so it is not included.
  - sdi-display --dump FILE writes the picture it was showing to a BMP
    when it exits.
  - New picture tests, cpmemu/tests/sdi/sdipic.py: Cromemco's programs,
    ours, and the test programs are run, and what sdi-display shows is
    compared with a stored picture.
  - SDI_CARD.md is corrected to match.
  - The 1.6 entry below said "Corrections the code had right all
    along: the SDI's resolutions are 188x121, 378x241, 376x242 and
    756x482". That was wrong for 12K: the right figures are 184x121
    and 368x242.

## 1.7 - 2026-12-19

Linux (preview: tested under WSL only)
  - First Linux package, cpmemu-1.7-linux-x64.tar.gz, for 64-bit x86
    Ubuntu 24.04 or newer. It has been tested under WSL on Windows 11,
    not yet on a real Linux PC. Known so far: under WSL the display
    windows can't be resized and the front panel's switch clicks come
    late (both may be WSL only); no sound-player or MIDI output yet.
  - cpmemu and cpmemutk build and run on Linux.
  - The six display programs build on Linux, and cpmemu starts them as
    on Windows (logs in logs/, window places kept). They close when
    cpmemu exits or is killed. MIDI follows later.
  - Serial ports work on Linux: com:/dev/ttyUSB0:9600,8N1 in a profile,
    and tek-display / d7a-player --serial /dev/ttyUSB0:9600. The user
    needs to be in the dialout group. Unplugging the adapter closes the
    port with a message, as on Windows.
  - The profile editor runs on Linux and lists /dev/ttyUSB* and
    /dev/ttyACM* as serial ports.
  - Linux package: packaging/make-dist.sh makes
    cpmemu-<version>-linux-x64.tar.gz with start.sh, stop.sh and
    GameNight.sh. Not in it yet: sound-player and MIDI output.
  - The profiles' welcome text now says to exit with QUIT at MON>, and
    that Ctrl-Break also works on Windows.
  - GUIDE.md has an "On Linux" section; the monitor, Tek, D+7A and sound
    card manuals say what differs on Linux.
  - The shipped profiles write paths with / (..\rom\x.hex is now
    ../rom/x.hex). Windows reads both; old profiles still work.

Fixes
  - The profile editor's disk picker for the Cromemco 16FDC compared the
    folder with \ only, so a profile writing CFDC_DISKS_DIR with / (as
    the shipped ones now do) listed no disks.
  - emulator.shutdown on the control port now ends cpmemu while it
    waits at MON>; before, it waited for the next GO or QUIT there.
  - Saving a snapshot to a path with many \ or " characters could
    overrun the control port's reply buffer. The reply is now sized
    after escaping.

## 1.6 - 2026-12-18

Manuals
  - Every manual in the package was checked against the program and
    corrected. Many examples showed output the program never printed;
    they now show real output, captured from cpmemu.
  - The card and display manuals (SOUND_CARD, D7A_CARD, APU_CARD,
    SDI_CARD, TEK_DISPLAY, ALTAIR_FDC, MODEM_CARD) were design notes
    written before the code, some still saying "nothing is built". Each
    now starts with a Quick start (the profile keys, which shipped
    profile uses it, how its window starts, a demo to run), followed by
    the reference. The design-era plans and decision logs are gone.
  - FRONT_PANEL.md, DISK_DISPLAY.md and COMPANIONS.md are rewritten the
    same way and are now in the package (docs\); the guide links to them.
  - GUIDE.md describes the unzipped package (start.bat, the folders,
    QUIT or Ctrl-Break to stop); building from source moved to a new
    Appendix C. fdcServer is not in the package, and the guide now says
    so. MON> FIF MOUNT re-reads a drive without restarting. The sound
    card runs sound-player.exe (SOUND_CART, SOUND_AUTOSTART). A diskmap
    can only use drives A B C D I. Links to files that are not in the
    package are gone.
  - MONITOR.md:
    - Walkthrough 7.3 searched MEMON/80 for a CALL that isn't in it; it
      now finds CALL FD59, and says how to load MEMON/80 on a bare
      machine (cpmemu.exe --no-config --rom rom\memon80.hex).
    - LOAD's shortest form is LOA (LO is taken by LOG and LOGIO); the
      examples used LO, which is refused. MEMON's boot command is BO,
      not B.
    - The LED bar's hex value is the lit pattern, the complement of the
      byte written, and the bar (and KEY) need a port FF card: CPA = on
      or a front panel.
    - Counts after + are decimal (EX 0100 +16 shows 16 bytes).
    - New section 6.10 gathers CARDS, CART, MODEM, APU, DCDD, FIF,
      CFDC, DISK, TIMING and SAVE/RESTORE. SAVE does not create
      folders.
  - Corrections the code had right all along: the SDI's resolutions are
    188x121, 378x241, 376x242 and 756x482, and bit-mapped bytes are 4x2
    pixel blocks; the APU is off unless APU = on; the D+7A's bytes are
    two's complement; an Altair boots with GO F800 then BOOT at the *
    prompt, and only one disk controller is active at a time.

Small fixes
  - cpmemu --help listed the monitor commands as G, R and L, which the
    monitor refuses; it now gives GO, RESET, LOAD and HELP.
  - MON> MODEM said "(bind failed)" for the first second after start,
    before the modem had opened its listener; it now says "(not
    listening)".
  - Profile help text: an SIO-2 or 88-2SIO card does not need a channel
    backend (a channel with none is idle), and TU-ART *_BAUD values are
    for information only. default.cnf and the guide's Appendix A are
    regenerated.
  - Profile comments: the altair, altair63k, altair8mb and z1 profiles no
    longer say to start frontpanel-display.exe by hand (cpmemu starts
    it); cromemco-sdi no longer says to start sdi-display.exe first;
    altair8mb's header gives BOOT, not B. d7a-player.cnf's notes match
    its hi_lo default.

## 1.5 - 2026-12-13

Companion windows
  - Every companion window (Dazzler, SDI, Tek, front panel, disk
    activity, D+7A player) reopens at the size and place it was last
    left, maximized if it was. One layout for all profiles, kept in
    <program>.window beside each exe; delete the file to reset. A place
    that is no longer on any screen is ignored.

Monitor
  - MON> CARDS names the port FF card after the front panel: "Sense
    switches" on an Altair, "Programmed I/O" on the IMSAI and Z-1 (it
    read "IMSAI CP-A" on every machine). FRONTPANEL and DISKVIEW are
    listed as "Front panel display" and "Disk activity display", with
    their status in place of "ports: (none)".
  - Welcome text: lines starting with #: in a profile are printed just
    before the first MON> prompt (or before the machine starts, for an
    AUTOSTART profile). Every shipped profile, and CPMEMU.CNF, now has
    one giving its boot steps, Ctrl-\ for MON>, Ctrl-Break or QUIT to
    exit, and HELP / F1. New MON> WELCOME command shows it again.
  - MON> command lines can be up to 255 characters (was 63, and longer
    lines were cut off without a word - a long DEPOSIT lost bytes, a long
    SAVE path saved somewhere else). A longer line rings the bell and is
    refused with "? line too long". DEPOSIT and SEARCH take up to 128
    bytes. Fixed: typing or pasting faster than the emulator reads (or a
    long control-port console.input) could drop characters past 255.
  - Quieter MON> prompt: "display connected" and other good-news
    messages that arrive after start-up now go only to logs\cpmemu.log
    instead of printing above MON>. Drops, failures and the front
    panel's POWER switch still show.
  - New MON> DISK [n] command: for each disk controller (IMSAI FIF with
    FIF = internal, MITS 88-DCDD, Cromemco 16FDC, Cromemco WDI-II) it
    lists the drives with their geometry, image and head position, then
    the last n sector reads and writes (16 if n is left out), then
    totals. First step towards the disk activity display
    (DISK_DISPLAY.md).
  - New MON> TIMING [ON|OFF] command: shows or switches the FIF's disk
    timing.
  - New MON> DOCS command: opens the manuals (now also shipped as HTML,
    see docs\index.html) in your web browser. DOCS BR opens the monitor
    manual at BREAK; DOCS SDI opens SDI_CARD. F1 at the MON> prompt does
    DOCS for the word typed so far.
  - MON> CLOCK now also shows the CPU's measured speed over the last
    3 s of running, e.g. "Measured:  523 MHz" at CLOCK 0 or 4.00 MHz at
    CLOCK 4. The control port's cpu.state gives it as "mhz" (with the
    setting as "mhz_set").
  - Fixed: a CP/M program waiting for a key (CP/M's own A> prompt
    included) could run the emulated CPU well below its clock setting,
    about 2 MHz at CLOCK 4 or CLOCK 0 in some console windows, because
    every console-status check asked Windows for input. It now asks at
    most once a millisecond, and the same for a TCP console.
  - Fixed: arrow and function keys at the MON> prompt no longer type
    stray characters ("[A", "OP") into the command line.

Disk timing
  - New FIF_TIMING key (off by default) for the IMSAI FIF with
    FIF = internal: each sector read or write completes when a real
    drive would have finished (8" floppy: 360 rpm, 10 ms a track, 25 ms
    head load; hard disk: 3000 rpm, 1 ms a track), while the BIOS waits
    on the result byte as it did on the real board. The CPU, console and
    displays keep running. Booting CP/M takes about 10 s instead of a
    blink. MON> TIMING ON|OFF switches it live.
  - With FIF = fdcserver, fdcServer's own Timing switch does the job and
    the profile editor greys the key out. cpmemutk ignores the key and
    says so. The other disk controllers have no timing.

Disk activity display
  - New window disk-display.exe: a platter for the drive in use (the
    last 4 sectors read or written lit as a trail, newest brightest,
    fading out once the disk is quiet), the head's
    track, 7-segment DRV / TRK / SID / SEC / DMA / RES readouts of the
    last access, and the drive list. Click a drive to keep it on the
    platter. disk-display --demo shows it without cpmemu.
  - New card "Disk activity display" (DISKVIEW, DISKVIEW_DISPLAY,
    DISKVIEW_AUTOSTART) connects cpmemu to it on port 13795. No shipped
    profile turns it on: switch it on in the profile editor (Disk group)
    or add DISKVIEW = on. Its Timing switch switches the FIF's disk
    timing.
  - It works with FIF = internal, the 88-DCDD and the 16FDC/WDI. With
    FIF = fdcserver (fdcServer has its own window) or no disk controller,
    cpmemu warns and leaves it off, and the profile editor greys the card
    out with the reason.

Cromemco D+7A I/O
  - Fixed: with d7a-player not running, the emulator ran at about 1/250
    speed (0.02 MHz instead of 4 MHz in GameNight). The card's connection
    attempt blocked for about 2 s each time and it retried every 2 s.
    It now connects in the background, and a player started later is
    still picked up.

Documentation
  - Every manual in docs\ now also comes as a web page (.html beside the
    .md), with a contents sidebar; open docs\index.html in a browser for
    the list. CHANGELOG.html sits beside CHANGELOG.md.

Front panel
  - Fixed: SINGLE STEP now steps one machine cycle per press, as the
    real IMSAI CP-A does, instead of one whole instruction. Stepping
    IN FF shows the opcode fetch, then the port byte, then the input
    cycle at FFFF; JMP shows its two address bytes. The instruction
    itself runs on its first press. panel.state reports the cycle as
    step_cycle / step_cycles.

Control port / MCP
  - Long MON> output (CARDS, DISK, HELP, memory dumps) now arrives
    whole. The control port used to keep only the last 256 characters a
    MON> command printed, so a client saw the bottom of the output only.
  - New methods disk.timing.get, disk.timing.set and disk.activity, and
    MCP tools disk_timing and disk_activity.

Profile editor
  - New Docs button (top right): opens the manuals in your web browser.
  - Closing the editor (Ctrl-C, or closing its console window) now closes
    its browser tab too, within about 4 s. If the tab has unsaved changes,
    or the browser won't let it close, it stays open and says "The profile
    editor has stopped" instead, with Save greyed out; starting the editor
    again on the same port brings it back to life.
  - A switch greyed out by the dry run (the disk activity display,
    FIF_TIMING) now greys as soon as the change that blocks it is made,
    not at the next redraw.
  - Dazzler and SDI with no display address set: the field now says
    "not set: the card has no display" with a Use 127.0.0.1:13750
    (SDI: Use 127.0.0.1) button, instead of grey example text that
    looked like a default. "Start ... with cpmemu" is no longer greyed
    out: switching it on fills in that address too.
  - host:port fields with a default (front panel, disk activity
    display) show the default port as the hint instead of "port".
  - File pickers (ROM, diskmap, DCDD/CFDC drives, sound cartridge) are
    filled when the card is shown. They used to load on the first
    click, which opened an empty "Pick..." list.

## 1.4 - 2026-12-04

Profile editor
  - Every switch reads the same way: a fixed label saying what it does,
    the switch, then "on" or "off". The autostart switch used to show its
    state as its label ("start by hand"), which read as the switch's name
    and so looked inverted. It now reads "Start sdi-display.exe with
    cpmemu  [switch]  off"; green = on = cpmemu starts the program. Card
    switches read "Fit this card".

Profiles
  - The package ships a smaller set: default, GameNight, dazzler, altair,
    altair63k, altair8mb, cromemco, cdos, cromix, cromemco-sdi, z1 and
    their DCDD/CFDC disk includes. quiet, tek4010, mandel, comms, midi,
    midi2, panel and sdi-demo are no longer included.
  - The front panel is on, and cpmemu starts frontpanel-display, in every
    profile (IMSAI panel for default, dazzler and GameNight, Altair panel
    for the altair profiles, Cromemco Z-1 panel for the Cromemco ones).
  - dazzler starts dazzler-display itself.
  - cromemco-sdi starts sdi-display itself and fits two 48KTP boards
    (SDI_48KTP = 2).

## 1.3 - 2026-12-03

Companions
  - The startup splash screen (splash.exe, emu.bmp) is gone.
  - New  cpmemu --show-companions  lists the companion programs a profile
    uses (dazzler-display, sdi-display, d7a-player, sound-player,
    frontpanel-display, tek-display) with the command line that starts
    each one, or says why one can't start (no display host set, a host on
    another machine, no cartridge). Add --json for a machine-readable
    list; --dry-run output gains the same "companions" block.
  - New keys: <channel>_DEVICE says what is plugged into a serial channel
    (none, tek, terminal, plotter, printer, midi, serial) on SIO-2,
    88-2SIO and TU-ART cards; SOUND_CART names the sound player's
    cartridge; DAZZLER_, SDI_, D7A_, SOUND_, FRONTPANEL_ and
    <channel>_AUTOSTART mark companions for cpmemu to start.
  - GameNight starts all of its windows itself; GameNight.bat is now just
    cpmemu --profile GameNight. New --no-autostart starts a profile
    without its companions.
  - Autostart: cpmemu starts each companion whose _AUTOSTART is on,
    unless one is already listening on its port. Their windows open
    without taking focus, so the window you started cpmemu from stays in
    front. Each program's output goes to logs\<program>.log instead of a
    console window, and they all close when cpmemu does (however it
    ends). cpmemu looks for the programs next to cpmemu.exe; one that is
    missing is reported and the machine runs without it.

Profile editor
  - Cards with a companion program show the command that starts it (with
    a Copy button) and a "Start automatically" switch, greyed out with the
    reason when cpmemu couldn't start it. Serial channels say what is
    plugged in; the sound card gets a cartridge picker.
  - Save writes each companion's command under its card as a "#>"
    comment and keeps those lines up to date. --dry-run warns about a #>
    line that no longer matches the profile.

Console and logs
  - Background messages (a display connecting or dropping, the modem
    ringing, a serial link failing, the front panel's POWER switch) no
    longer land in the middle of the screen. They are all written to
    logs\cpmemu.log next to cpmemu.exe. At the MON> prompt they print and
    the prompt is redrawn with what you had typed; while CP/M runs they
    wait, and the next MON> prompt says how many arrived.
  - New MON> LOG [name] [n] shows the last lines of that log, or of an
    autostarted companion's (LOG DAZZLER, LOG SOUND, ...). LOGIO's
    shortest prefix is now LOGI.

## 1.2 - 2026-12-01

Front panel (new)
  - frontpanel-display.exe: working IMSAI 8080, Altair 8800 and Cromemco
    Z-1 front panels, drawn from photographs of the real machines. The
    lights follow the emulated bus, glowing in proportion to how often
    each line is high. The switches run the machine: RUN / STOP, SINGLE
    STEP, EXAMINE, DEPOSIT, RESET / EXT CLR, PROTECT (Altair, Z-1) and
    POWER. The high address toggles are the sense switches read by
    IN FFh. Start the display, then  cpmemu --profile panel ; see
    docs\GUIDE.md section 7.
  - New keys FRONTPANEL, FRONTPANEL_MODEL (imsai | altair | cromemco),
    FRONTPANEL_DISPLAY and FRONTPANEL_FPS. New profiles\panel.cnf; the
    altair, altair63k, altair8mb and z1 profiles have the lines to
    uncomment. No profile turns the panel on by default.
  - POWER off darkens the panel and holds the CPU; POWER on is a full
    power-on reset with random RAM, as real RAM wakes up.
  - With a panel connected, HALT lights HLTA and stays halted instead of
    opening MON>. MON> GO / STEP wake a powered-off panel.
  - The panel costs nothing when it is off; while it is connected the
    CPU runs about 9% slower unthrottled.
  - Control port: panel.state and panel.press (MCP panel_state /
    panel_press).
  - The panel library and artwork come from z80pack; see
    LICENSES\frontpanel.txt. The Altair photographs are for
    non-commercial use.
  - stop.bat also closes frontpanel-display.

Profile editor (new)
  - profile-editor.exe: a visual editor for the profiles, opened in your
    web browser (this PC only). A backplane of every card with on/off
    switches; each card's settings with controls that only offer what the
    board allows; live port and memory maps; problems that jump to the
    setting; Save keeps comments and layout and is refused if cpmemu
    wouldn't start the profile. Double-click it, or see docs\GUIDE.md
    section 4.
  - stop.bat also closes the profile editor.

S-100 bus
  - Several cards can now answer the same port, as on a real bus: a write
    reaches every card that decodes the port, and a read returns the AND of
    their values (low wins; an idle bus reads FF).
  - Port 40h is shared by design between Cromemco bank select and the SDI's
    48KTP RAM, so CDOS / Cromix / RDOS profiles can now use the 48KTP.
  - Any other overlap prints a "bus:" warning at start-up and the machine
    still runs. MON> CARDS lists shared ports and marks each one
    [by design] or [OVERLAP].

Cards and profiles
  - Up to four SIO-2s (SIO2, SIO2B, SIO2C, SIO2D) and four 88-2SIOs
    (SIO88 .. SIO88D). <card>_BASE sets each card's jumpered address: a
    16-port block for the SIO-2, any 4-port base for the 88-2SIO.
  - New base keys D7A_BASE, SOUND_BASE, SOUND_MIDI_BASE, PTR300_BASE and
    DAZZLER_BASE. The old D7A_PORT_BASE, SOUND_PORT, SOUND_MIDI_PORT and
    PTR300_PORT still work.
  - A base the board's jumpers can't produce (SIO2B_BASE = 21,
    D7A_BASE = 1C) stops cpmemu with an error. D7A_PORT_BASE must now be a
    multiple of 08.
  - z1 profile: boots again (it hung at RDOS "Standby"). It now uses
    Cromemco banking on port 40h instead of the Z80pack MMU.
  - FIF is no longer required: like every other card, no FIF line means no
    FIF controller (it used to stop cpmemu at start-up).
  - A serial card that is switched on is fitted even with nothing attached:
    SIO2 = on with no channel backend now answers its ports (the channels
    stay idle), like a real board on the bus. Before, it was left out.
  - TU-ART and PTR-300 have on/off keys like the other cards: TUART0A = on
    with TUART0A_CHA = <backend>, and PTR300 = on with PTR300_BACKEND. The
    older TUART0A = cmd and PTR300_BACKEND-only forms still work.
  - The shipped profiles and CPMEMU.CNF now list only the cards they fit;
    the "X = off" lines are gone (every card is off unless switched on).
    Each machine is unchanged.
  - New profiles\default.cnf: every setting cpmemu understands, card by
    card, with its ports, allowed values and help, set up as a minimal
    console machine. Copy it to start a profile of your own.

Control port / MCP
  - cpu.pause now holds the CPU until cpu.run (it used to report a stop
    and carry on running). Ctrl-\ from a paused CPU opens MON> as usual.

Reset and power-on
  - AUTOSTART is the machine's power-on jump and now applies to every
    reset: MON> RESET and the control port's cpu.reset start the CPU at
    the AUTOSTART address (0000 without one), as a real CPU board's
    power-on jump circuit does. Before, they always went to 0000.
  - New RAM_POWERON = zero | random: random fills RAM with garbage at
    start-up, as real RAM wakes up. RAM_SEED = n repeats the pattern.
    Default zero, as before.

Command line
  - --dry-run [FILE] (or with --profile NAME) checks a config without
    starting anything: every key with the file and line it came from,
    which card answers each port (and any overlaps), the memory map,
    errors and warnings, and the exit code a real start would give.
  - --dump-schema prints every card, key and rule as JSON.
  - --dump-default-cnf prints the default profile.
  - GUIDE.md Appendix A (the key reference) is now generated from the
    same card descriptions, so it lists every key and stays current.

Companions
  - GameNight.bat: sound-player now closes when cpmemu does, however
    cpmemu ends (Ctrl-ScrollLock, crash). New sound-player option
    --exit-on-disconnect.
  - stop.bat also stops sdi-display.

## 1.1 - 2026-10-07

Z80 CPU
  - The Z80 now passes ZEXALL (all 67 groups; 62 before) as well as ZEXDOC.
    Block instructions (LDI/LDIR, CPI/CPIR, INI/INIR, OUTI/OTIR and the
    decrementing forms) set every flag like a real Z80, including the
    undocumented ones.
  - EI now delays interrupts by one instruction, as on the real chip, so an
    interrupt handler ending in EI / RETI can no longer nest a pending
    interrupt before it returns.
  - An NMI no longer overwrites IFF2, so RETN restores the right interrupt
    state after nested NMIs.
  - An index prefix (DD/FD) that does not apply to the next opcode now runs as
    one instruction with it: no interrupt can land between them.
  - The R register counts like a real Z80 for DD CB instructions and when an
    interrupt or NMI is taken.
  - Fixes ported from the MSXEMU project's Z80 core. Instruction timing is
    unchanged.

Cromix
  - The second and third WDI hard disks (hd1.hdd, hd2.hdd) now ship with empty
    Cromix filesystems, mounted at /hd1 and /hd2 on every boot (about 10 MB
    each). The hd1/hd2 "HDD FILE DOES NOT EXIST" messages at start-up are gone.
  - docs\GUIDE.md: leave Cromix with "shutdown" before closing the window, and
    do not run "flush" by hand (it is a background daemon).

## 1.0 - 2026-10-04

  - First runtime (unzip-and-run) package.
  - Disks served in-process by the built-in FIF core (no server, no Python).
  - VC++ runtime DLLs bundled; nothing to install.
