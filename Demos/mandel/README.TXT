================================================================
 MANDEL.COM - Mandelbrot set on a Tektronix 4010, drawn by the
              Am9511 APU
================================================================

MANDEL computes the Mandelbrot set  z = z^2 + c  entirely on the
Am9511A arithmetic processor (the S-100 hardware floating-point
chip) and plots it on a Tektronix 4010 storage-tube terminal.
The Z80 never does floating point itself - it only shuttles
4-byte operands to and from the chip and issues its opcodes.

Points that stay bounded for the whole iteration limit are drawn
as a solid in-set silhouette (the classic cardioid and bulb);
escaped points are left dark.


WHAT YOU NEED
-------------
  * An Am9511 APU on the bus (ports A2 = data, A3 = command /
    status).  Without it, MANDEL hangs in the APU busy-wait.
  * A Tektronix 4010 (or the tek-display program) on the Tek
    wire.  By default that wire is the console's VT132 AUX
    port - see WIRE MODES below.


QUICK START
-----------
  A>B:
  B>MANDEL              full set, 256x256, over the AUX port
  B>MANDEL /1024        full set at 1024x1024
  B>MANDEL /SIO         use a dedicated Tek channel instead

The set fills in, then MANDEL enters the interactive zoom loop
and runs until you press  X .


COMMAND-LINE SWITCHES
---------------------
Switches are read from the CP/M command tail, in any order.

  /128  /256  /512  /1024
        Render resolution.  Default /256.  256 is responsive;
        1024 is crisp but the solid interior is slow to fill.

  /P1=re,im   /P2=re,im
        Two corners given as complex (math) coordinates - the
        same  re,im  decimals that the "Position N set at ..."
        report prints (e.g. -0.743640,0.131825).  Give both and
        MANDEL jumps straight to that box instead of the full
        view, so you can find a region at 256 and re-render it
        at 1024.  The coordinates are absolute, so they reproduce
        a region found at any depth of zoom.  Corner order and
        direction do not matter.

  /AUX                              (this is the DEFAULT)
        Drive the Tek through the console's VT132 AUX port, the
        way PLOT.COM does.  The Tek bytes ride the console wire
        bracketed by  ESC [ ? 3 8 h  (AUX on) and  ESC <ETX>
        (AUX off); the terminal relays the bracketed run out its
        AUX port to the Tek, while ordinary text still shows on
        the screen.  The Tek port defaults to the console channel
        (02/03) and the 8251 is left alone (CP/M owns it).

  /SIO
        Opt out of AUX and drive a dedicated Tek serial channel
        (default 04/05).  Use this with a real, separate Tek
        wire, or to keep the Tek off the console channel.  Full
        click-to-zoom either way.

  /PORT=NN
        Tek data port = NN (hex); status / control = NN+1.
        Overrides the mode default (02 for AUX, 04 for /SIO).
        Example for a card-2 channel:  /PORT=22 .

  /INIT
        Program the 8251 USART on the Tek channel before plotting
        (reset; mode 8N1, x16; TxEN RxEN DTR RTS).  Needed on
        real hardware in /SIO mode if CP/M did not set up that
        channel.  Ignored in AUX mode (CP/M owns the console
        UART) and a no-op against cpmemu.

Examples:
  MANDEL /1024
  MANDEL /512 /P1=-0.745,0.113 /P2=-0.735,0.123
  MANDEL /SIO /1024 /PORT=22 /INIT


WIRE MODES
----------
MANDEL talks to the Tek over one serial channel.  There are two
ways to wire it:

  AUX (default) - the Tek hangs off the console terminal's AUX
      port, so its bytes share the single console wire.  This is
      how a real VT100+Tek rig and the High Nibble emulator are
      built.  On cpmemu, the profile's CON_AUX relay splits the
      bracketed run off to tek-display.

  /SIO - the Tek has its own dedicated serial channel (04/05 by
      default), separate from the console.  Use on real hardware
      with a second UART, or whenever you do not want the Tek on
      the console wire.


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
mode the Tek's report rides the AUX return path into console
input, and MANDEL's TKIN reads it off the console status / data
ports - exactly how a real VT100 returns its AUX port's input.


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


BUILD (on CP/M, with Microsoft M80 / L80)
-----------------------------------------
  M80 =MANDEL              assemble MANDEL.MAC -> MANDEL.REL
  L80 MANDEL,MANDEL/N/E    link             -> MANDEL.COM

If MACRO / ENDM will not assemble, your M80.COM is the corrupt
20224-byte MACRO-80 3.44 build - use the 20096-byte build.


Neil Breeden & Claude, 2026.
