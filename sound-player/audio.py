"""Audio rendering for sound-player.

Step 2b: a MIDI rendering path via FluidSynth + a SoundFont. Wraps
pyfluidsynth's Synth + MidiPlayer with a small track-name → GM
program-change pre-processor so the GB-style MIDIs (tracks named
`Square 1`, `Square 2`, `Wave`, `Noise`) render as their intended
voicings on any GM SoundFont, without touching the source MIDI.

Two import-time concerns we handle here so callers don't have to:

  1. pyfluidsynth has a hardcoded `os.add_dll_directory(
     'C:\\tools\\fluidsynth\\bin')` at module top. If that path
     doesn't exist on the host, the import raises. We monkey-patch
     `os.add_dll_directory` to silently swallow FileNotFoundError
     for the duration of the import.

  2. We add `<sound-player>/.fluidsynth/bin/` to the Windows DLL
     search path so libfluidsynth-3.dll can be loaded without
     installing FluidSynth system-wide. README documents how to
     populate that folder.
"""

from __future__ import annotations

import contextlib
import logging
import os
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

# ---- pyfluidsynth load workaround -------------------------------------

from respath import resource_base            # noqa: E402

_HERE = resource_base()
_LOCAL_FS_DIR = _HERE / ".fluidsynth" / "bin"

if sys.platform == "win32":
    if _LOCAL_FS_DIR.is_dir():
        os.add_dll_directory(str(_LOCAL_FS_DIR))
        os.environ["PATH"] = str(_LOCAL_FS_DIR) + os.pathsep + os.environ.get("PATH", "")

    # pyfluidsynth (1.3.4) does add_dll_directory('C:\tools\fluidsynth\bin')
    # at import time and explodes if that path doesn't exist. Wrap the
    # call in a swallow that returns a no-op cookie object so the import
    # path completes regardless of the host's directory layout.
    _orig_add_dll_directory = os.add_dll_directory

    class _NoopCookie:
        def close(self):
            pass

    def _safe_add_dll_directory(path):
        try:
            return _orig_add_dll_directory(path)
        except (FileNotFoundError, OSError):
            return _NoopCookie()

    os.add_dll_directory = _safe_add_dll_directory  # type: ignore[assignment]

import fluidsynth                                    # noqa: E402
import mido                                          # noqa: E402

if sys.platform == "win32":
    os.add_dll_directory = _orig_add_dll_directory   # restore

# pyfluidsynth 1.3.4 doesn't expose fluid_player_set_loop in its
# Synth wrapper, so we bind it directly off the loaded CDLL. The
# symbol is in libfluidsynth-3.dll. Argument is the loop count
# (-1 = forever, 1 = play once, etc.).
import ctypes  # noqa: E402
_fl_set_loop = fluidsynth._fl.fluid_player_set_loop
_fl_set_loop.argtypes = [ctypes.c_void_p, ctypes.c_int]
_fl_set_loop.restype = ctypes.c_int

_LOG_CB_TYPE = ctypes.CFUNCTYPE(None, ctypes.c_int, ctypes.c_char_p, ctypes.c_void_p)
_fl_set_log = fluidsynth._fl.fluid_set_log_function
_fl_set_log.argtypes = [ctypes.c_int, _LOG_CB_TYPE, ctypes.c_void_p]
_fl_set_log.restype = _LOG_CB_TYPE
_NULL_LOG_CB = _LOG_CB_TYPE(lambda level, msg, data: None)


@contextlib.contextmanager
def _silenced_libfluidsynth():
    saved = [_fl_set_log(level, _NULL_LOG_CB, None) for level in range(5)]
    try:
        yield
    finally:
        for level, cb in enumerate(saved):
            _fl_set_log(level, cb, None)


def probe_audio_drivers() -> list[tuple[str, str]]:
    """Try each known FluidSynth audio driver in turn. Returns a list
    of (driver_name, status_string) — status is "OK" if the driver
    starts and yields the device, otherwise a short error string.
    Useful as a --list-drivers helper so users can see what's actually
    compiled into the bundled libfluidsynth-3.dll on this host."""
    candidates = [
        # Windows
        "dsound", "wasapi", "waveout",
        # cross-platform
        "sdl3", "sdl2", "portaudio", "jack",
        # Unix-y (mostly here for completeness; bundled lib is Windows-only)
        "alsa", "pulseaudio", "pipewire", "coreaudio",
    ]

    # Silence libfluidsynth's chatty "Couldn't find audio driver X" /
    # "MIDI in devices not found" error stream during probing — we're
    # asking precisely those questions and don't need each individual
    # answer printed.
    results: list[tuple[str, str]] = []
    with _silenced_libfluidsynth():
        for drv in candidates:
            try:
                fs = fluidsynth.Synth(samplerate=44100, gain=0.0)
            except Exception as e:
                results.append((drv, f"Synth() failed: {e}"))
                continue
            try:
                fs.start(driver=drv)
                # pyfluidsynth doesn't raise on bad driver names — it
                # stores a NULL audio_driver handle. Check explicitly.
                if not fs.audio_driver:
                    results.append((drv, "not in this build"))
                else:
                    results.append((drv, "OK"))
            except Exception as e:
                msg = str(e)
                if len(msg) > 80:
                    msg = msg[:77] + "..."
                results.append((drv, f"failed: {msg}"))
            finally:
                try: fs.delete()
                except Exception: pass
    return results

# ---- Track-name → GM program mapping ----------------------------------

# General MIDI program numbers (0-based as used by program_change). The
# Square Lead and Saw Lead voices are the closest stock-GM matches for
# the Game Boy's pulse and wave channels; for the noise channel we
# route to MIDI percussion (channel 9) with a snare-ish key.
GM_SQUARE_LEAD = 80   # "Lead 1 (square)"
GM_SAW_LEAD    = 81   # "Lead 2 (sawtooth)"
GM_BIRD_TWEET  = 122  # decent fallback for a wave/noise oddity

# Map a MIDI track name to a GM program override. Returning None means
# "leave the channel alone" (the SoundFont's default for whatever the
# MIDI specifies, or program 0 if it doesn't).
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
    channel 0 (one mixed monophonic stream). FluidSynth needs distinct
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
    """
    mf = mido.MidiFile(str(in_path))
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
    """Wraps a FluidSynth Synth + MidiPlayer for one playback at a time.

    play(path) loops the file forever via FluidSynth's player loop count.
    stop() halts. play(another) swaps the loaded MIDI cleanly.
    shutdown() releases everything.

    Audio output goes through FluidSynth's built-in driver (DirectSound
    on Windows by default). No PCM thread we have to feed ourselves.
    """

    def __init__(self, soundfont_path: Path,
                 audio_driver: str = "dsound",
                 sample_rate: int = 44100,
                 gain: float = 2.0):
        self._lock = threading.Lock()
        self._sf_path = soundfont_path
        # Silence libfluidsynth's startup chatter - it logs "not enough
        # MIDI in devices" (we don't want a MIDI keyboard) and a probe
        # for a DirectSound device named "default" that always misses
        # before falling through to the real default. Both are benign.
        with _silenced_libfluidsynth():
            self._synth = fluidsynth.Synth(samplerate=sample_rate, gain=gain)
            try:
                self._synth.start(driver=audio_driver)
            except Exception:
                self._synth.delete()
                raise
        self._sfid = self._synth.sfload(str(soundfont_path))
        # Default program 0 on every channel (FluidSynth picks the
        # SoundFont's bank-0 program-0 as a baseline; track-name
        # overrides will replace this where they apply).
        for ch in range(16):
            self._synth.program_select(ch, self._sfid, 0, 0)
        # FluidSynth player handle (opaque pointer from
        # new_fluid_player). None when no song is loaded.
        self._player_ptr = None
        # Path to the pre-processed MIDI for the current playback.
        # We write to a temp file because FluidSynth's player loads
        # by path, and we don't want to overwrite the cart's source.
        self._tmp_path: Path | None = None
        # Watcher thread (once-mode only). Daemon — we don't join it.
        self._watcher: threading.Thread | None = None
        logging.info("audio: FluidSynth synth started with %s on '%s'",
                     soundfont_path.name, audio_driver)

    def _release_temp(self) -> None:
        if self._tmp_path is not None:
            try:
                self._tmp_path.unlink()
            except OSError:
                pass
            self._tmp_path = None

    def _release_player(self) -> None:
        """Stop and free the current FluidSynth player, if any. Caller
        must hold _lock."""
        if self._player_ptr is None:
            return
        fluidsynth.fluid_player_stop(self._player_ptr)
        # fluid_player_join blocks until the player thread exits — keeps
        # us from deleting under it. Localhost playback is instantaneous
        # to stop, so this returns quickly.
        try:
            fluidsynth.fluid_player_join(self._player_ptr)
        except Exception:
            pass
        fluidsynth.delete_fluid_player(self._player_ptr)
        self._player_ptr = None
        for ch in range(16):
            self._synth.all_notes_off(ch)

    def play(self, midi_path: Path, loop: bool = True,
             on_end=None) -> None:
        """Load and start playback of midi_path. Replaces any currently-
        playing song. Caller is expected to send NOW_PLAYING to cpmemu
        after this returns.

        loop=True  : FluidSynth's player loops the file forever.
        loop=False : Plays through once. When the song reaches its end
                     a watcher thread fires `on_end()` so the caller
                     can emit NOW_STOPPED to cpmemu.

        on_end is ignored when loop=True. on_end runs on the watcher
        thread, *not* the caller's thread; it must be safe to call
        without holding the renderer's lock.
        """
        with self._lock:
            self._release_player()
            self._release_temp()

            # Reset every channel to the SoundFont's program 0 before
            # the new song's overrides apply.
            for ch in range(16):
                self._synth.program_select(ch, self._sfid, 0, 0)

            # Pre-process: rebind tracks to per-track channels, inject
            # program-change events. Save to a temp file FluidSynth's
            # player can consume.
            mf = preprocess_midi_for_gb(midi_path)
            fd, tmp_str = tempfile.mkstemp(prefix="sndply-", suffix=".mid")
            os.close(fd)
            tmp = Path(tmp_str)
            mf.save(str(tmp))
            self._tmp_path = tmp

            ptr = fluidsynth.new_fluid_player(self._synth.synth)
            if not ptr:
                self._release_temp()
                raise RuntimeError("new_fluid_player returned NULL")
            try:
                if fluidsynth.fluid_player_add(ptr, str(tmp).encode("utf-8")) != 0:
                    raise RuntimeError(f"fluid_player_add failed for {tmp}")
                # FluidSynth loop count: -1 = forever, 1 = play once.
                _fl_set_loop(ptr, -1 if loop else 1)
                if fluidsynth.fluid_player_play(ptr) != 0:
                    raise RuntimeError("fluid_player_play failed")
            except Exception:
                fluidsynth.delete_fluid_player(ptr)
                self._release_temp()
                raise

            self._player_ptr = ptr
            # Once-mode: kick off a watcher that fires on_end when the
            # song ends naturally. Loop-mode never ends naturally so no
            # watcher is needed.
            if not loop and on_end is not None:
                self._watcher = threading.Thread(
                    target=self._watch_end, args=(ptr, on_end), daemon=True)
                self._watcher.start()
            else:
                self._watcher = None

    def _watch_end(self, ptr, on_end) -> None:
        """Worker thread (once-mode only). Block until the FluidSynth
        player thread exits — that happens when the song reaches its
        end OR when fluid_player_stop is called from _release_player.
        Distinguish the two by checking, under the renderer lock,
        whether self._player_ptr is still our ptr: if a concurrent
        stop()/play() ran it'd have nulled or replaced the slot.
        Only the natural-end case calls on_end."""
        try:
            fluidsynth.fluid_player_join(ptr)
        except Exception as e:
            logging.warning("MidiRenderer watcher join raised: %s", e)
            return
        with self._lock:
            natural_end = (self._player_ptr == ptr)
        if natural_end:
            logging.debug("audio: MIDI song ended naturally; firing on_end")
            try:
                on_end()
            except Exception as e:
                logging.warning("MidiRenderer on_end raised: %s", e)

    def stop(self) -> None:
        with self._lock:
            self._release_player()
            self._release_temp()

    def shutdown(self) -> None:
        with self._lock:
            self._release_player()
            self._release_temp()
            try:
                self._synth.delete()
            except Exception:
                pass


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
    on Windows (typically WASAPI). FluidSynth's audio session can
    coexist (DirectSound) — they're separate clients of the device.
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
