"""sound-player — CPMEMU sound-card audio renderer (Step 2a skeleton).

Listens on a TCP socket for the cpmemu sound card to connect.
Decodes the wire protocol from SOUND_CARD.md §6.1, dispatches to a
cart directory loaded at startup, and acks every command. Audio
decoders: `.mid` slots are sequenced out to the host MIDI synth via
winmm (see audio.py MidiRenderer); `.sid` slots shell out to
sidplayfp.exe (SidRenderer); `.wav` is stub-acked.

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


# PLAY flags (SOUND_CARD.md section 5): bit 0 = loop, bit 1 = play the
# whole cart in order (OUT B0h,4n), starting at the slot given.
FLAG_LOOP = 0x01
FLAG_ALL  = 0x02


def _start(sock, slots, state, midi, sid, slot, loop, on_end, ack_flags) -> bool:
    """Start the song in `slot` and send NOW_PLAYING [slot, ack_flags].
    Caller holds state["lock"]. Returns False (and sends nothing) when
    the slot is empty or its renderer can't play it."""
    if slot >= MAX_SLOTS or slot not in slots:
        logging.info("PLAY slot=%d → empty (no file at this slot)", slot)
        return False
    file = slots[slot]
    ext = file.suffix.lower()
    if ext in (".mid", ".sid"):
        r, kind = (midi, "MIDI") if ext == ".mid" else (sid, "SID")
        if r is None:
            logging.info("PLAY slot=%d → %s (%s: no renderer; replying "
                         "NOW_STOPPED)", slot, file.name, kind)
            return False
        try:
            r.play(file, loop=loop, on_end=on_end)
        except Exception as e:
            logging.error("PLAY slot=%d → %s failed: %s", slot, file.name, e)
            return False
        logging.info("PLAY slot=%d → %s (%s, %s)", slot, file.name, kind,
                     "all, in turn" if ack_flags & FLAG_ALL else "loop")
    else:
        # WAV and other extensions are placeholders for now. Stub-ack so
        # cpmemu sees the slot as "playing" even though no audio comes
        # out. Such a slot never ends, so PLAY ALL stays on it.
        logging.info("PLAY slot=%d → %s (%s decoder not yet wired; stub ack)",
                     slot, file.name, ext or "no-ext")
    state["playing"] = slot
    send_frame(sock, FRAME_NOW_PLAYING, bytes([slot, ack_flags]))
    return True


def _play_in_turn(sock, slots, state, midi, sid, slot, gen) -> None:
    """PLAY ALL: play `slot` once, then the next slot in the cart, and
    round again after the last. Empty or unplayable slots are skipped.
    Caller holds state["lock"]."""
    order = sorted(slots)
    later = [n for n in order if n >= slot]
    tries = later + [n for n in order if n < slot]
    for n in tries:
        on_end = _make_advance(sock, slots, state, midi, sid, n, gen)
        if _start(sock, slots, state, midi, sid, n, False, on_end, FLAG_ALL):
            return
    logging.info("PLAY ALL: nothing in the cart can play; NOW_STOPPED")
    state["playing"] = None
    send_frame(sock, FRAME_NOW_STOPPED)


def _make_advance(sock, slots, state, midi, sid, slot, gen):
    """on_end for a PLAY ALL song: start the next one. The renderer calls
    on_end from its own playing thread, which a new play() would wait
    for, so the next song is started from a fresh thread. `gen` drops a
    song that ends after a STOP, another PLAY or a disconnect."""
    def advance():
        with state["lock"]:
            if state["gen"] != gen or state["playing"] != slot:
                return
            nxt = [n for n in sorted(slots) if n > slot]
            first = nxt[0] if nxt else min(slots)
            logging.info("PLAY ALL: slot %d ended; next slot %d", slot, first)
            try:
                _play_in_turn(sock, slots, state, midi, sid, first, gen)
            except OSError as e:
                logging.warning("PLAY ALL: send failed: %s", e)
    return lambda: threading.Thread(target=advance, daemon=True).start()


def handle_play(sock, slots, payload, state, midi, sid) -> None:
    # Per SOUND_CARD.md §4.1, every PLAY reinitializes the cart's replay
    # engine — i.e. any currently-playing song is halted before we even
    # decide whether the new request is honourable.
    #
    # state["lock"] serializes us against the renderer watcher threads
    # (which fire on_end when a song played once ends naturally), and
    # state["gen"] marks every older on_end as stale.
    with state["lock"]:
        _stop_all(midi, sid)
        state["playing"] = None
        state["gen"] += 1

        if len(payload) != 2:
            logging.warning("PLAY payload was %d bytes, expected 2; ignoring",
                            len(payload))
            send_frame(sock, FRAME_NOW_STOPPED)
            return
        slot  = payload[0]
        flags = payload[1]
        if flags & FLAG_ALL:
            logging.info("PLAY ALL from slot %d", slot)
            _play_in_turn(sock, slots, state, midi, sid, slot & 0x0F,
                          state["gen"])
            return
        # The protocol carries an once/loop flag, but the player always
        # loops a single song: it should keep playing until the game
        # sends another PLAY (or a STOP). Otherwise short pieces leave
        # dead air between game events.
        if not _start(sock, slots, state, midi, sid, slot, True, None, FLAG_LOOP):
            send_frame(sock, FRAME_NOW_STOPPED)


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
        state["gen"] += 1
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
    # by renderer watcher threads' on_end callbacks. See _make_advance.
    state: dict = {"playing": None, "gen": 0, "lock": threading.Lock()}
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
    except OSError as e:
        # cpmemu going away shows up as a reset, an abort (WinError 10053
        # when it exits) or a broken pipe on our next send. All mean the
        # same: the client is gone.
        logging.info("client connection lost (%s)", e.__class__.__name__)
    finally:
        # Disconnect cleanup — quiet the renderers and prevent any
        # watcher-thread on_end from trying to send on the closing
        # socket. Lock keeps us coherent against an in-flight watcher.
        with state["lock"]:
            if state["playing"] is not None:
                _stop_all(midi, sid)
            state["playing"] = None
            state["gen"] += 1
        client.close()
        logging.info("client closed")

# ---- Entry point ------------------------------------------------------

from respath import resource_base


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--cart", type=Path, required=True,
                        help="cart directory (scanned for 0.<ext>..15.<ext>).")
    parser.add_argument("--midi-device", type=int, default=None,
                        help="host MIDI output device index for .mid slots "
                             "(default: the Windows default synth / MIDI_MAPPER).")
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
    parser.add_argument("--exit-on-disconnect", action="store_true",
                        help="exit when the first client disconnects (launchers "
                             "use this so the player closes with cpmemu, however "
                             "cpmemu ends). Default: wait for the next client.")
    parser.add_argument("--verbose", "-v", action="store_true",
                        help="enable debug logging (PING/PONG, send confirmations)")
    args = parser.parse_args(argv)

    logging.basicConfig(
        level=logging.DEBUG if args.verbose else logging.INFO,
        format="%(asctime)s %(levelname)-7s %(message)s",
        datefmt="%H:%M:%S",
    )

    slots = load_cart(args.cart)
    logging.info("cart %s loaded: %d slot(s) populated", args.cart, len(slots))
    for slot in sorted(slots):
        logging.info("  slot %2d = %s", slot, slots[slot].name)

    midi_renderer = None
    try:
        from audio import MidiRenderer
        midi_renderer = MidiRenderer(device=args.midi_device)
    except Exception as e:
        logging.error("MIDI renderer init failed: %s", e)
        logging.error("MIDI slots will reply NOW_STOPPED; SID/WAV unaffected.")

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
            # cpmemu only drops the connection when it exits (or when a send
            # to us failed, i.e. we're already broken), so a disconnect means
            # the emulator is gone.
            if args.exit_on_disconnect:
                logging.info("client gone and --exit-on-disconnect set; exiting")
                return 0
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
