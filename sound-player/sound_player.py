"""sound-player — CPMEMU sound-card audio renderer (Step 2a skeleton).

Listens on a TCP socket for the cpmemu sound card to connect.
Decodes the wire protocol from SOUND_CARD.md §6.1, dispatches to a
cart directory loaded at startup, and acks every command. **No audio
is rendered yet** — every PLAY logs the slot mapping and replies
NOW_PLAYING; STOP logs and replies NOW_STOPPED. Audio decoders
(FluidSynth for MIDI, libsidplayfp for SID) come in Step 2b / Step 4.

Usage:
    python sound_player.py --cart carts/tetris

Posture: localhost-only, single concurrent client. Same shape as
mcp-bridge and dazzler-display.
"""

from __future__ import annotations

import argparse
import logging
import socket
import struct
import sys
import threading
from pathlib import Path

# ---- Wire protocol constants (must match SOUND_CARD.md §6.1) ----------

# Frame types — cpmemu → player.
FRAME_PLAY       = 0x01
FRAME_STOP       = 0x02
FRAME_PING       = 0x03
FRAME_CART_QUERY = 0x04

# Frame types — player → cpmemu.
FRAME_NOW_PLAYING = 0x80
FRAME_NOW_STOPPED = 0x81
FRAME_PONG        = 0x82
FRAME_CART_INFO   = 0x83

FRAME_NAMES = {
    FRAME_PLAY:        "PLAY",
    FRAME_STOP:        "STOP",
    FRAME_PING:        "PING",
    FRAME_CART_QUERY:  "CART_QUERY",
    FRAME_NOW_PLAYING: "NOW_PLAYING",
    FRAME_NOW_STOPPED: "NOW_STOPPED",
    FRAME_PONG:        "PONG",
    FRAME_CART_INFO:   "CART_INFO",
}

MAX_SLOTS = 16

# Format codes for CART_INFO (must match SOUND_CARD.md §6.1).
FORMAT_UNKNOWN = 0
FORMAT_MIDI    = 1
FORMAT_SID     = 2
FORMAT_WAV     = 3
EXT_TO_FORMAT  = {".mid": FORMAT_MIDI, ".sid": FORMAT_SID, ".wav": FORMAT_WAV}

CART_NAME_MAX = 32   # spec: truncate filenames to keep frames small

# ---- Cart loader ------------------------------------------------------

def load_cart(cart_dir: Path) -> dict[int, Path]:
    """Scan cart_dir for slot files named `<index>.<ext>` where index
    is 0..15. Extension is preserved on the file but the slot number
    is what addresses it. Empty slots are simply absent.
    """
    if not cart_dir.is_dir():
        raise SystemExit(f"cart directory not found: {cart_dir}")
    slots: dict[int, Path] = {}
    for entry in sorted(cart_dir.iterdir()):
        if not entry.is_file():
            continue
        try:
            slot = int(entry.stem)
        except ValueError:
            continue
        if not (0 <= slot < MAX_SLOTS):
            continue
        if slot in slots:
            logging.warning(
                "slot %d ambiguous: keeping %s, ignoring %s",
                slot, slots[slot].name, entry.name,
            )
            continue
        slots[slot] = entry
    return slots

# ---- Frame I/O --------------------------------------------------------

def recv_exact(sock: socket.socket, n: int) -> bytes | None:
    """Read exactly n bytes, or return None on EOF / short read."""
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            return None
        buf.extend(chunk)
    return bytes(buf)


def send_frame(sock: socket.socket, frame_type: int, payload: bytes = b"") -> None:
    """Length-prefixed frame: [u16 BE length][type byte][payload].
    `length` covers the type byte and the payload."""
    body = bytes([frame_type]) + payload
    header = struct.pack(">H", len(body))
    sock.sendall(header + body)
    logging.debug("→ %s payload=%d", FRAME_NAMES.get(frame_type, f"0x{frame_type:02X}"), len(payload))

# ---- Frame dispatch ---------------------------------------------------

def _stop_all(midi, sid):
    """Tell every renderer to stop. Best-effort — exceptions are
    logged and ignored so a broken renderer doesn't keep us from
    starting a different one."""
    for r in (midi, sid):
        if r is None:
            continue
        try:
            r.stop()
        except Exception as e:
            logging.warning("%s.stop() raised: %s", type(r).__name__, e)


def _make_on_end(sock, state, slot):
    """Build a callback the renderer's watcher thread will fire when a
    once-mode song reaches its end. Sends NOW_STOPPED to cpmemu and
    clears state["playing"]. The state["lock"] guard makes it safe
    against concurrent handle_play / handle_stop on the dispatch thread,
    and the slot check filters out stale callbacks from songs that have
    already been superseded. (Stale callbacks are also filtered at the
    renderer level via its self._lock + ptr/proc identity check, but
    belt-and-braces here is cheap.)"""
    def on_end():
        with state["lock"]:
            if state["playing"] != slot:
                logging.debug("on_end for slot %d: already superseded "
                              "(playing=%s); not sending NOW_STOPPED",
                              slot, state["playing"])
                return
            logging.info("on_end: once-mode slot %d ended; sending NOW_STOPPED",
                         slot)
            state["playing"] = None
            try:
                send_frame(sock, FRAME_NOW_STOPPED)
            except OSError as e:
                logging.warning("on_end send_frame failed: %s", e)
    return on_end


def handle_play(sock, slots, payload, state, midi, sid) -> None:
    # Per SOUND_CARD.md §4.1, every PLAY reinitializes the cart's replay
    # engine — i.e. any currently-playing song is halted before we even
    # decide whether the new request is honourable. Hoisting _stop_all to
    # the top makes that invariant uniform and fixes the "PLAY for an
    # empty/missing slot left the previous song playing" bug, which used
    # to bite every early-exit path below.
    #
    # state["lock"] serializes us against the renderer watcher threads
    # (which fire on_end when a once-mode song ends naturally). Without
    # the lock, an on_end firing mid-handle_play could send a stale
    # NOW_STOPPED for the song we're about to replace.
    with state["lock"]:
        _stop_all(midi, sid)
        state["playing"] = None

        if len(payload) != 2:
            logging.warning("PLAY payload was %d bytes, expected 2; ignoring",
                            len(payload))
            send_frame(sock, FRAME_NOW_STOPPED)
            return
        slot  = payload[0]
        flags = payload[1]
        # The protocol carries an once/loop flag, but the player always
        # loops: a song should keep playing until the game sends another
        # PLAY (or a STOP). Otherwise short pieces leave dead air between
        # game events. The flag is logged for visibility only.
        requested_loop = bool(flags & 0x01)
        loop  = True
        mode  = "loop" if requested_loop else "once→loop (forced)"

        if slot >= MAX_SLOTS or slot not in slots:
            logging.info("PLAY slot=%d (%s) → empty (no file at this slot)",
                         slot, mode)
            send_frame(sock, FRAME_NOW_STOPPED)
            return
        file = slots[slot]
        ext = file.suffix.lower()

        # on_end is only consulted by the renderer in once mode.
        on_end = _make_on_end(sock, state, slot) if not loop else None

        # Format dispatch. Only one renderer can be sounding at a time
        # and they were already quieted at the top of this block.
        if ext == ".mid":
            if midi is None:
                logging.info("PLAY slot=%d → %s (MIDI: no renderer; --soundfont "
                             "not supplied; replying NOW_STOPPED)", slot, file.name)
                send_frame(sock, FRAME_NOW_STOPPED)
                return
            try:
                midi.play(file, loop=loop, on_end=on_end)
            except Exception as e:
                logging.error("PLAY slot=%d → %s failed: %s", slot, file.name, e)
                send_frame(sock, FRAME_NOW_STOPPED)
                return
            logging.info("PLAY slot=%d → %s (MIDI, %s)", slot, file.name, mode)
            state["playing"] = slot
            send_frame(sock, FRAME_NOW_PLAYING, bytes([slot, 0x01 if loop else 0x00]))
            return

        if ext == ".sid":
            if sid is None:
                logging.info("PLAY slot=%d → %s (SID: no renderer; --sidplayer "
                             "not supplied or sidplayfp.exe missing; replying "
                             "NOW_STOPPED)", slot, file.name)
                send_frame(sock, FRAME_NOW_STOPPED)
                return
            try:
                sid.play(file, loop=loop, on_end=on_end)
            except Exception as e:
                logging.error("PLAY slot=%d → %s failed: %s", slot, file.name, e)
                send_frame(sock, FRAME_NOW_STOPPED)
                return
            logging.info("PLAY slot=%d → %s (SID, %s)", slot, file.name, mode)
            state["playing"] = slot
            send_frame(sock, FRAME_NOW_PLAYING, bytes([slot, 0x01 if loop else 0x00]))
            return

        # WAV and other extensions are placeholders for now. Stub-ack so
        # cpmemu sees the slot as "playing" even though no audio comes out.
        # Once-mode never auto-stops here because we have no decoder to
        # detect end-of-song; callers will need to STOP explicitly.
        logging.info("PLAY slot=%d → %s (%s decoder not yet wired; stub ack)",
                     slot, file.name, ext or "no-ext")
        state["playing"] = slot
        send_frame(sock, FRAME_NOW_PLAYING, bytes([slot, 0x01 if loop else 0x00]))


def handle_stop(sock, state, midi, sid) -> None:
    # Same lock as handle_play — keeps renderer watcher threads from
    # racing in a stale on_end NOW_STOPPED while we're processing the
    # bus STOP.
    with state["lock"]:
        if state["playing"] is None:
            logging.debug("STOP (already stopped)")
        else:
            logging.info("STOP (was playing slot %d)", state["playing"])
            _stop_all(midi, sid)
        state["playing"] = None
        send_frame(sock, FRAME_NOW_STOPPED)


def handle_ping(sock) -> None:
    logging.debug("PING")
    send_frame(sock, FRAME_PONG)


def handle_cart_query(sock, slots) -> None:
    """Build a CART_INFO frame describing the current cart and send it."""
    payload = bytearray()
    payload.append(len(slots))
    for slot in sorted(slots):
        path = slots[slot]
        fmt = EXT_TO_FORMAT.get(path.suffix.lower(), FORMAT_UNKNOWN)
        name = path.name.encode("utf-8")[:CART_NAME_MAX]
        payload.append(slot)
        payload.append(fmt)
        payload.append(len(name))
        payload.extend(name)
    logging.debug("CART_QUERY → CART_INFO with %d slot(s), payload=%d bytes",
                  len(slots), len(payload))
    send_frame(sock, FRAME_CART_INFO, bytes(payload))


def dispatch(sock, slots, frame_type, payload, state, midi, sid) -> None:
    if frame_type == FRAME_PLAY:
        handle_play(sock, slots, payload, state, midi, sid)
        return
    if frame_type == FRAME_STOP:
        handle_stop(sock, state, midi, sid)
        return
    if frame_type == FRAME_CART_QUERY:
        handle_cart_query(sock, slots)
        return
    if frame_type == FRAME_PING:
        handle_ping(sock)
        return
    logging.warning(
        "unknown frame type 0x%02X (payload %d bytes); ignored",
        frame_type, len(payload),
    )

# ---- Connection loop --------------------------------------------------

def serve_one(client: socket.socket, addr: tuple[str, int],
              slots: dict[int, Path], midi, sid) -> None:
    logging.info("client connected from %s:%d", *addr)
    # state["lock"] is held by handle_play / handle_stop and acquired
    # by renderer watcher threads' on_end callbacks. See _make_on_end.
    state: dict = {"playing": None, "lock": threading.Lock()}
    try:
        while True:
            header = recv_exact(client, 2)
            if header is None:
                logging.info("client disconnected (EOF on header)")
                return
            (length,) = struct.unpack(">H", header)
            if length == 0:
                logging.warning("zero-length frame; disconnecting")
                return
            body = recv_exact(client, length)
            if body is None:
                logging.info("client disconnected (EOF mid-frame)")
                return
            frame_type = body[0]
            payload = body[1:]
            dispatch(client, slots, frame_type, payload, state, midi, sid)
    except ConnectionResetError:
        logging.info("client connection reset")
    finally:
        # Disconnect cleanup — quiet the renderers and prevent any
        # watcher-thread on_end from trying to send on the closing
        # socket. Lock keeps us coherent against an in-flight watcher.
        with state["lock"]:
            if state["playing"] is not None:
                _stop_all(midi, sid)
            state["playing"] = None
        client.close()
        logging.info("client closed")

# ---- Entry point ------------------------------------------------------

from respath import resource_base


def _default_soundfont() -> Path | None:
    """First `.sf2` bundled next to the program (or under `.fluidsynth/`),
    used as the `--soundfont` default so a standalone build plays MIDI with
    no flag. Returns None if none is present (dev checkout without one)."""
    base = resource_base()
    for d in (base / ".fluidsynth", base):
        if d.is_dir():
            fonts = sorted(d.glob("*.sf2"))
            if fonts:
                return fonts[0]
    return None


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--cart", type=Path,
                        help="cart directory (scanned for 0.<ext>..15.<ext>). "
                             "Required unless --list-drivers is used.")
    parser.add_argument("--list-drivers", action="store_true",
                        help="probe FluidSynth audio drivers on this host, "
                             "print which ones work, and exit. Useful for "
                             "picking --audio-driver.")
    parser.add_argument("--soundfont", type=Path, default=_default_soundfont(),
                        help="SF2 SoundFont for MIDI playback. Defaults to a "
                             "bundled .sf2 if present (standalone builds ship "
                             "one); otherwise MIDI slots reply NOW_STOPPED "
                             "until you pass one — see README.")
    parser.add_argument("--audio-driver", default="dsound",
                        help="FluidSynth audio driver (default: dsound). "
                             "Try wasapi, sdl3, portaudio, waveout if dsound "
                             "fails.")
    parser.add_argument("--gain", default=2.0, type=float,
                        help="FluidSynth master gain (0.0..10.0; "
                             "default 2.0). Lower if you hear clipping, "
                             "higher if it's too quiet.")
    parser.add_argument("--sidplayer", type=Path,
                        default=resource_base() / ".sidplayfp" / "sidplayfp.exe",
                        help="Path to sidplayfp.exe for SID playback. "
                             "Default looks in .sidplayfp/sidplayfp.exe; "
                             "missing file ⇒ .sid slots reply NOW_STOPPED.")
    parser.add_argument("--host", default="127.0.0.1",
                        help="bind host (default: 127.0.0.1)")
    parser.add_argument("--port", default=13751, type=int,
                        help="bind port (default: 13751; one above "
                             "dazzler-display's 13750)")
    parser.add_argument("--verbose", "-v", action="store_true",
                        help="enable debug logging (PING/PONG, send confirmations)")
    args = parser.parse_args(argv)

    logging.basicConfig(
        level=logging.DEBUG if args.verbose else logging.INFO,
        format="%(asctime)s %(levelname)-7s %(message)s",
        datefmt="%H:%M:%S",
    )

    if args.list_drivers:
        from audio import probe_audio_drivers
        results = probe_audio_drivers()
        print("FluidSynth audio drivers (working ones can be passed to --audio-driver):")
        for name, status in results:
            mark = "[ok]" if status == "OK" else "    "
            print(f"  {mark} {name:12} {status}")
        return 0

    if args.cart is None:
        parser.error("--cart is required (unless --list-drivers is used)")

    slots = load_cart(args.cart)
    logging.info("cart %s loaded: %d slot(s) populated", args.cart, len(slots))
    for slot in sorted(slots):
        logging.info("  slot %2d = %s", slot, slots[slot].name)

    midi_renderer = None
    if args.soundfont is not None:
        if not args.soundfont.is_file():
            raise SystemExit(f"soundfont not found: {args.soundfont}")
        try:
            from audio import MidiRenderer
            midi_renderer = MidiRenderer(args.soundfont,
                                         audio_driver=args.audio_driver,
                                         gain=args.gain)
        except Exception as e:
            logging.error("MIDI renderer init failed: %s", e)
            logging.error("MIDI slots will reply NOW_STOPPED; SID/WAV unaffected.")
    else:
        logging.info("no --soundfont supplied: MIDI slots will reply NOW_STOPPED")

    sid_renderer = None
    if args.sidplayer.is_file():
        try:
            from audio import SidRenderer
            sid_renderer = SidRenderer(args.sidplayer)
        except Exception as e:
            logging.error("SID renderer init failed: %s", e)
            logging.error("SID slots will reply NOW_STOPPED; MIDI unaffected.")
    else:
        logging.info("sidplayfp.exe not found at %s: SID slots will "
                     "reply NOW_STOPPED", args.sidplayer)

    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind((args.host, args.port))
    server.listen(1)
    logging.info("listening on %s:%d (single-client)", args.host, args.port)

    try:
        while True:
            client, addr = server.accept()
            serve_one(client, addr, slots, midi_renderer, sid_renderer)
    except KeyboardInterrupt:
        logging.info("interrupted, shutting down")
        return 0
    finally:
        server.close()
        for r in (midi_renderer, sid_renderer):
            if r is None:
                continue
            try: r.shutdown()
            except Exception: pass


if __name__ == "__main__":
    sys.exit(main())
