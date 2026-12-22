"""Audio rendering for sound-player.

MIDI cart slots are rendered by sequencing the file out to a HOST MIDI
synth (the Windows default GM synth, or a chosen device) via the OS
multimedia API (winmm) - no in-process software synthesis, no SoundFont.
That keeps the player license-free: mido (MIT) parses the file and winmm
(an OS API) plays it. A small track-name -> GM program pre-processor maps
the GB-style MIDIs (tracks named `Square 1`, `Wave`, `Noise`) onto stock
GM voices first.

SID cart slots are handled by SidRenderer (shelling out to sidplayfp.exe).
"""

from __future__ import annotations

import ctypes
import logging
import subprocess
import sys
import threading
from ctypes import wintypes
from pathlib import Path

import mido

# ---- winmm MIDI output (ctypes) ---------------------------------------

_MIDI_MAPPER = 0xFFFFFFFF   # (UINT)-1 = the Windows default MIDI device

if sys.platform == "win32":
    _winmm = ctypes.WinDLL("winmm")
    # midiOutOpen(LPHMIDIOUT, UINT device, DWORD_PTR cb, DWORD_PTR inst, DWORD flags)
    _winmm.midiOutOpen.argtypes = [ctypes.POINTER(wintypes.HANDLE), wintypes.UINT,
                                   ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD]
    _winmm.midiOutOpen.restype = wintypes.UINT
    _winmm.midiOutShortMsg.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    _winmm.midiOutShortMsg.restype = wintypes.UINT
    _winmm.midiOutReset.argtypes = [wintypes.HANDLE]
    _winmm.midiOutClose.argtypes = [wintypes.HANDLE]
    _winmm.midiOutGetNumDevs.restype = wintypes.UINT
else:
    _winmm = None


def _pack_short(msg: "mido.Message") -> int:
    """Pack a mido channel/short message into the winmm midiOutShortMsg
    layout: status | data0<<8 | data1<<16."""
    b = msg.bytes()
    dw = b[0]
    if len(b) > 1:
        dw |= b[1] << 8
    if len(b) > 2:
        dw |= b[2] << 16
    return dw


# ---- Track-name → GM program mapping ----------------------------------

# General MIDI program numbers (0-based as used by program_change). The
# Square Lead and Saw Lead voices are the closest stock-GM matches for
# the Game Boy's pulse and wave channels; for the noise channel we
# route to MIDI percussion (channel 9) with a snare-ish key.
GM_SQUARE_LEAD = 80   # "Lead 1 (square)"
GM_SAW_LEAD    = 81   # "Lead 2 (sawtooth)"
GM_BIRD_TWEET  = 122  # decent fallback for a wave/noise oddity

# Map a MIDI track name to a GM program override. Returning None means
# "leave the channel alone" (the synth's default for whatever the MIDI
# specifies, or program 0 if it doesn't).
def map_track_name_to_program(name: str) -> int | None:
    n = (name or "").strip().lower()
    if n.startswith("square 1") or n.startswith("square 2"):
        return GM_SQUARE_LEAD
    if n == "wave":
        return GM_SAW_LEAD
    if n == "noise":
        return GM_BIRD_TWEET
    return None

def _track_name(track) -> str:
    for ev in track:
        if ev.type == "track_name":
            return ev.name
    return ""

def preprocess_midi_for_gb(in_path: Path) -> mido.MidiFile:
    """Rewrite a MIDI so each named track lives on its own MIDI
    channel with the right GM program.

    The GB Korobeiniki MIDI we test against keeps every track on
    channel 0 (one mixed monophonic stream). The synth needs distinct
    channels to render distinct voices, so we walk the tracks, rebind
    their channel-bearing events to a per-track channel, and inject a
    program_change at the start so each voice picks up its target
    timbre.

    Channel allocation:
      * `Noise` tracks → channel 9 (GM drum bus). The note pitches
        index drum kit voices, which is the closest stock-GM analogue
        to the GB noise generator's percussive role.
      * Everything else → next free channel in 0..15, skipping 9.
        Overflow past 15 collides on the last channel — fine for
        files with ≤16 named tracks.

    Only a file whose notes are all on ONE channel is rewritten. An
    ordinary General MIDI file (the Christmas cart's songs) already puts
    each part on its own channel, with its own program and its drums on
    channel 9; rewriting it would squash parts together and turn the
    drums into notes, so it is played as it is.
    """
    mf = mido.MidiFile(str(in_path))
    used = {ev.channel for track in mf.tracks for ev in track
            if ev.type == "note_on"}
    if len(used) > 1:
        logging.debug("audio: %s uses channels %s - played as it is",
                      in_path.name, sorted(used))
        return mf
    next_ch = 0
    DRUM_CH = 9

    def claim_channel() -> int:
        nonlocal next_ch
        ch = next_ch
        next_ch += 1
        if next_ch == DRUM_CH:
            next_ch += 1
        if next_ch > 15:
            next_ch = 15      # collapse remainder onto last channel
        return min(ch, 15)

    for track in mf.tracks:
        name = _track_name(track)
        nlower = name.strip().lower()
        is_noise = nlower == "noise"
        target_ch = DRUM_CH if is_noise else claim_channel()
        prog = map_track_name_to_program(name)

        # Rewrite every channel-bearing event in this track.
        for ev in track:
            if not ev.is_meta and hasattr(ev, "channel"):
                ev.channel = target_ch

        # Inject the program change at the start (after meta events).
        # The drum channel ignores program changes, so skip there.
        if prog is not None and not is_noise:
            insert_at = 0
            for j, ev in enumerate(track):
                if not ev.is_meta:
                    insert_at = j
                    break
            else:
                insert_at = len(track)
            pc = mido.Message("program_change",
                              channel=target_ch, program=prog, time=0)
            # If we're inserting in front of an event, push that event's
            # delta time onto our PC so timing stays right and zero out
            # the next event.
            if insert_at < len(track):
                pc.time = 0   # PC fires at "now"
            track.insert(insert_at, pc)
            logging.debug("audio: track %r → ch%d, program %d",
                          name, target_ch, prog)
        else:
            logging.debug("audio: track %r → ch%d (no program override)",
                          name, target_ch)

    return mf

# ---- MidiRenderer -----------------------------------------------------

class MidiRenderer:
    """Sequences a MIDI file out to a host MIDI device via winmm.

    play(path) starts a worker thread that pre-processes the file and
    plays its events in real time (mido paces them, tempo-aware). With
    loop=True the song repeats until stop() or the next play(). With
    loop=False it plays once and fires on_end() at the natural end.
    stop() silences immediately; shutdown() closes the device.

    Rendering happens on whatever synth the host MIDI device points at
    (the built-in Microsoft GS Wavetable Synth by default). We only emit
    MIDI - no samples, no SoundFont.
    """

    def __init__(self, device: int | None = None):
        if _winmm is None:
            raise RuntimeError("winmm MIDI output is only available on Windows")
        self._lock = threading.Lock()
        self._thread: threading.Thread | None = None
        self._stop = threading.Event()
        self._hmo: wintypes.HANDLE | None = None

        dev = _MIDI_MAPPER if device is None else (wintypes.UINT(int(device)).value)
        h = wintypes.HANDLE()
        rc = _winmm.midiOutOpen(ctypes.byref(h), dev, None, None, 0)
        if rc != 0:
            raise RuntimeError(f"midiOutOpen failed (device={device}, err={rc})")
        self._hmo = h
        logging.info("audio: MIDI out opened (%s) → host synth; %u device(s) present",
                     "default device" if device is None else f"device {device}",
                     _winmm.midiOutGetNumDevs())

    # ---- internals (worker thread) ----
    def _send(self, msg) -> None:
        if self._hmo is not None:
            _winmm.midiOutShortMsg(self._hmo, _pack_short(msg))

    def _silence(self) -> None:
        """Turn off all notes on all channels (midiOutReset)."""
        if self._hmo is not None:
            _winmm.midiOutReset(self._hmo)

    def _worker(self, midi_path: Path, loop: bool, on_end) -> None:
        try:
            mf = preprocess_midi_for_gb(midi_path)
        except Exception as e:
            logging.error("audio: MIDI parse failed for %s: %s", midi_path, e)
            return
        while not self._stop.is_set():
            for msg in mf.play():          # real-time, tempo-aware; skips meta
                if self._stop.is_set():
                    break
                if msg.is_meta or msg.type == "sysex":
                    continue               # (cart MIDIs don't use SysEx)
                self._send(msg)
            if not loop:
                break
            self._silence()                # clean note-off between loops
        self._silence()
        if not loop and not self._stop.is_set() and on_end is not None:
            logging.debug("audio: MIDI song ended naturally; firing on_end")
            try:
                on_end()
            except Exception as e:
                logging.warning("MidiRenderer on_end raised: %s", e)

    def _stop_worker(self) -> None:
        """Caller holds _lock."""
        t = self._thread
        self._thread = None
        if t is not None:
            self._stop.set()
            self._silence()                # immediate quiet
            t.join(timeout=2.0)

    # ---- public API ----
    def play(self, midi_path: Path, loop: bool = True, on_end=None) -> None:
        with self._lock:
            self._stop_worker()
            self._stop = threading.Event()
            self._thread = threading.Thread(
                target=self._worker, args=(midi_path, loop, on_end), daemon=True)
            self._thread.start()

    def stop(self) -> None:
        with self._lock:
            self._stop_worker()

    def shutdown(self) -> None:
        with self._lock:
            self._stop_worker()
            if self._hmo is not None:
                _winmm.midiOutReset(self._hmo)
                _winmm.midiOutClose(self._hmo)
                self._hmo = None


# ---- SidRenderer ------------------------------------------------------

class SidRenderer:
    """Wraps `sidplayfp.exe` as a subprocess for SID playback.

    libsidplayfp doesn't ship pre-built Windows binaries as a library,
    and its Python bindings need a from-source build via MSYS2.
    Sidplayfp's *console player* binary, on the other hand, ships
    pre-built Windows zips — we reuse that and treat it like a
    one-shot child process: spawn on play(), kill on stop().

    Trade-offs vs. an in-process binding:
      + No build chain, no DLL ABI worries, no cffi.
      + Crashes don't take down sound-player.
      - Per-song ~50-100 ms spawn cost (fine for our use case;
        cpmemu only writes PLAY when the user wants music).
      - We can't twiddle SID register state at runtime (not needed
        — the spec says songs loop until stopped, no other control).

    Audio output goes through whatever default device sidplayfp picks
    on Windows (typically WASAPI). The MIDI path's winmm output can
    coexist — they're separate clients of the audio device.
    """

    def __init__(self, sidplayer_path: Path):
        if not sidplayer_path.is_file():
            raise FileNotFoundError(f"sidplayfp.exe not found at {sidplayer_path}")
        self._exe = sidplayer_path
        self._proc: subprocess.Popen | None = None
        self._lock = threading.Lock()
        # Watcher thread (once-mode only). Daemon — we don't join it.
        self._watcher: threading.Thread | None = None
        logging.info("audio: SID renderer ready (%s)", sidplayer_path)

    def _release_proc(self) -> None:
        """Kill the current sidplayfp subprocess, if any. Caller must
        hold _lock."""
        if self._proc is None:
            return
        if self._proc.poll() is None:
            try:
                self._proc.terminate()
                # Brief grace period for clean device release; force-kill
                # if it lingers.
                try:
                    self._proc.wait(timeout=0.5)
                except subprocess.TimeoutExpired:
                    self._proc.kill()
                    self._proc.wait(timeout=0.5)
            except Exception as e:
                logging.warning("audio: sidplayfp terminate failed: %s", e)
        self._proc = None

    def play(self, sid_path: Path, loop: bool = True,
             on_end=None) -> None:
        """Spawn sidplayfp.exe to play sid_path. Replaces any currently-
        playing SID.

        loop=True  : -ol -t0 → endless looping.
        loop=False : Single play-through using sidplayfp's default tune
                     length. Subprocess exits when the song ends; the
                     watcher thread fires `on_end()` so the caller can
                     emit NOW_STOPPED.

        on_end is ignored when loop=True. on_end runs on the watcher
        thread, not the caller's thread.
        """
        with self._lock:
            self._release_proc()
            # -q1  : quiet (warnings/errors only — keeps stderr usable)
            # -ol  : enable looping (loop mode only)
            # -t0  : play length 0 = endless (paired with -ol gives forever)
            # default sub-tune
            if loop:
                args = [str(self._exe), "-ol", "-q1", "-t0", str(sid_path)]
            else:
                # No -ol, no -t — sidplayfp uses its compiled-in default
                # (3:30) and exits. In practice handle_play forces
                # loop=True so this branch is dormant; left intact in
                # case the player ever exposes once-mode again.
                args = [str(self._exe), "-q1", str(sid_path)]
            try:
                # Detach stdin so the player doesn't try to read keypresses
                # for sub-tune skipping; capture stderr for diagnostics.
                self._proc = subprocess.Popen(
                    args,
                    stdin=subprocess.DEVNULL,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
                )
            except Exception as e:
                logging.error("audio: sidplayfp spawn failed: %s", e)
                self._proc = None
                raise
            logging.debug("audio: sidplayfp pid=%d args=%s",
                          self._proc.pid, args)
            # Once-mode: watch for natural exit (song reached its end)
            # and fire on_end. _release_proc() will null self._proc out
            # from under the watcher to mark "we killed it, not natural".
            if not loop and on_end is not None:
                self._watcher = threading.Thread(
                    target=self._watch_end,
                    args=(self._proc, on_end),
                    daemon=True,
                )
                self._watcher.start()
            else:
                self._watcher = None

    def _watch_end(self, proc, on_end) -> None:
        """Worker thread (once-mode only). Block on subprocess.wait()
        until sidplayfp exits — naturally at end-of-song, or because
        _release_proc() killed it. Distinguish by checking under the
        renderer lock whether self._proc is still our `proc`: a
        concurrent stop()/play() would have nulled or replaced it."""
        try:
            proc.wait()
        except Exception as e:
            logging.warning("SidRenderer watcher wait raised: %s", e)
            return
        with self._lock:
            natural_end = (self._proc is proc)
        if natural_end:
            logging.debug("audio: SID song ended naturally (exit code %s); "
                          "firing on_end", proc.returncode)
            try:
                on_end()
            except Exception as e:
                logging.warning("SidRenderer on_end raised: %s", e)

    def stop(self) -> None:
        with self._lock:
            self._release_proc()

    def shutdown(self) -> None:
        with self._lock:
            self._release_proc()
