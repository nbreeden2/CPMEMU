================================================================
 MANDEL.COM - Mandelbrot set on a Tek 40xx, drawn by the
              Am9511 APU
================================================================

MANDEL computes the Mandelbrot set  z = z^2 + c  entirely on the
Am9511A arithmetic processor (the S-100 hardware floating-point
chip) and plots it on a Tektronix 40xx storage-tube terminal.
The Z80 never does floating point itself - it only shuttles
4-byte operands to and from the chip and issues its opcodes.

Points that stay bounded for the whole iteration limit are drawn
as a solid in-set silhouette (the classic cardioid and bulb);
escaped points are left dark.


WHAT YOU NEED
-------------
  * An Am9511 APU on the bus (ports A2 = data, A3 = command /
    status).  Without it, MANDEL hangs in the APU busy-wait.
  * A Tek 40xx display reachable over a serial channel.  MANDEL
    is generic about how it connects - see OUTPUT below.


OUTPUT - HOW MANDEL REACHES THE Tek 40xx
----------------------------------------
MANDEL.COM is generic in operation.  It can output to a Tek 40xx
connected to the AUX port of a VTxxx terminal - the default, and
how the High Nibble IMSAI 8080 emulated system is set up.  It can
also output to a plain RS-232 serial port.  The receiving end can
be a COM port on a Windows PC running a Tek 40xx emulator, a real
Tek 40xx terminal, or any hardware or software that emulates a
Tek 40xx over a serial line.

  Example: I run MANDEL.COM on my physical IMSAI 8080.  It outputs
  to a physical SIO-2 S-100 card (8251 UARTs); a USB-to-RS232
  adapter connects that to the PC.

Which serial card and ports MANDEL uses is set when you assemble
it - see BUILDING and OTHERS.TXT.  Two run-time choices remain:
  /AUX  the Tek 40xx rides the console terminal's AUX port (deflt)
  /SIO  the Tek 40xx has its own serial channel
Both are described under WIRE MODES.


QUICK START
-----------
  A>B:
  B>MANDEL              full set, 256x256, over the AUX port
  B>MANDEL /512         full set at 512x512
  B>MANDEL /SIO         use a dedicated serial channel instead

The set fills in, then MANDEL enters the interactive zoom loop
and runs until you press  X .


COMMAND-LINE SWITCHES
---------------------
Switches are read from the CP/M command tail, in any order.

  /128  /256  /512  /1024
        Render resolution.  Default /256.  256 is responsive;
        higher is crisper but the solid interior is slow to fill.
        /1024 needs a display that can show 1024 rows: the High
        Nibble emulated Tek 40xx and the RTR Tek 40xx emulator
        can; a physical Tek 4010 tops out near 760 rows, so use
        /512 there.

  /P1=re,im   /P2=re,im
        Two corners given as complex (math) coordinates - the
        same  re,im  decimals that the "Position N set at ..."
        report prints (e.g. -0.743640,0.131825).  Give both and
        MANDEL jumps straight to that box instead of the full
        view, so you can find a region at 256 and re-render it
        higher.  The coordinates are absolute, so they reproduce
        a region found at any depth of zoom.  Corner order and
        direction do not matter.

  /AUX                              (this is the DEFAULT)
        Drive the Tek 40xx through the console terminal's VT132
        AUX port.  The Tek bytes ride the console wire bracketed
        by  ESC [ ? 3 8 h  (AUX on) and  ESC <ETX>  (AUX off); the
        terminal relays the bracketed run out its AUX port to the
        Tek 40xx, while ordinary text still shows on the screen.
        Uses the console UART; the UART is left alone (CP/M owns
        it).

  /SIO
        Drive a serial channel connected to a Tek 40xx terminal -
        a real second channel, separate from the console.  Use
        this on hardware with a dedicated Tek wire.  Full
        click-to-zoom either way.

The serial card, the ports, and whether to initialise the /SIO
channel are all set when MANDEL is assembled (MANDEL.INC).  There
is no /PORT or /INIT switch - that is a build-time property now.
See BUILDING.

Examples:
  MANDEL /512
  MANDEL /256 /P1=-0.745,0.113 /P2=-0.735,0.123
  MANDEL /SIO /512


WIRE MODES
----------
MANDEL talks to the Tek 40xx over one serial channel, chosen at
run time:

  AUX (default) - the Tek 40xx hangs off the console terminal's
      AUX port, sharing the single console wire.  This is how a
      real VTxxx+Tek rig and the High Nibble emulator are built.
      On cpmemu the CON_AUX relay splits the bracketed run off to
      the Tek display.

  /SIO - the Tek 40xx is on its own serial channel, separate from
      the console.  Not present on the High Nibble / Z80PACK
      (which has only the one console UART), so it is for real
      hardware or a fuller emulator.


INTERACTIVE ZOOM (GIN)
----------------------
After each render MANDEL prints  Zoom: Nx  (the magnification vs
the full view) and enters Tek GIN (graphic-input) mode.  A
crosshair follows the mouse.

  * Left-click two opposite corners of a box to zoom in.  Any
    two opposite corners, any direction.  Each click prints
    "Position N set at re,im" (and rings the bell) - copy those
    two lines into  /P1=  /P2=  to reproduce the region later.
  * Right-click  resets to the full set.
  * Press  X     exits back to CP/M.

The click comes back over the same wire MANDEL plots to.  In AUX
mode the Tek 40xx report rides the AUX return path into console
input, and MANDEL's TKIN reads it off the console status / data
ports - exactly how a real VTxxx returns its AUX port's input.


HOW IT WORKS
------------
APU ports     A2 = data (push / pop the 4 float bytes), A3 =
              command and status.  The status BUSY bit (bit 7)
              gates each operation; the SIGN bit (bit 6) carries
              the result of the escape test.

Floats        live in chip-native 4-byte format in memory.  Every
              constant is built from integers with the APU's FLTS
              (int -> float), so there are no hand-coded float
              bytes.  The Z80 moves floats with block I/O - OTIR
              to push (ascending), INDR to pop (descending) -
              which fits the chip's LIFO byte stack.

Escape test   each iteration forms  mag = zx^2 + zy^2 , then
              mag - 4  on the APU, and reads the status SIGN bit.
              Sign set means mag < 4 (stay); clear means the point
              escaped.  Points that survive MAXIT (= 48) loops are
              in the set and get drawn.

Vector fill   ESC FF clears the tube.  Scanning each row, MANDEL
              tracks the contiguous in-set run(s) and draws each
              as a solid band - GS, a dark move, then a draw
              vector, one horizontal stroke per scanline.  Solid,
              no halftone gaps, and far fewer bytes on the wire
              than plotting every point.

Resolution    is a runtime choice (/128 .. /1024), held as one
              value  CELLSH = log2(1024 / NX) .  The full view is
              square:  re in [-2.25, 0.75],  im in [-1.5, 1.5].

Precision     the Am9511 is single precision (24-bit mantissa,
              about 7 digits).  The deepest useful zoom is roughly
              2^24, about 1.5e7.  Past that, neighbouring pixels
              compute the same value and the boundary goes blocky,
              then flat.


BUILDING (on CP/M, with Microsoft M80 / L80)
--------------------------------------------
  SUBMIT MANDEL            runs MANDEL.SUB:
    M80 =MANDEL            assemble MANDEL.MAC + MANDEL.INC
    L80 MANDEL,MANDEL/N/E  link              -> MANDEL.COM

The serial card is a build-time choice in MANDEL.INC (default =
IMSAI SIO-2 / 8251).  To target an Altair 88-2SIO (6850) or
another card, edit MANDEL.INC and reassemble.  MANDEL.MAC never
changes.  OTHERS.TXT has the card table and the details.

If MACRO / ENDM will not assemble, your M80.COM is the corrupt
20224-byte MACRO-80 3.44 build - use the 20096-byte build.


Neil Breeden & Claude, 2026.
