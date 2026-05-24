# d7a-player

Sibling process for the Cromemco **D+7A I/O** card in cpmemu. When
the D+7A card writes an analog DAC byte, the bytes are streamed
here over TCP and (in later phases) rendered as live audio,
digital-port LEDs, and analog-input sliders.

See `../D7A_CARD.md` for the full design and wire protocol.

## Status

**Phase C7.3 skeleton.** TCP listener on port 13753; accepts one
client at a time and hex-dumps every byte received to stdout. No
protocol parsing, no SDL3, no audio device yet. C7.4 adds the
wire protocol framing; C7.5 adds live audio playback.

## Build

```
build.bat
```

Requires MSVC (any reasonably modern Visual Studio with C++ tools).
The skeleton has no third-party dependencies — SDL3 wiring comes
in C7.5 when audio output lands.

Output: `build\d7a-player.exe`.

## Run

```
d7a-player [port]    # default 13753
```

The player listens on `127.0.0.1:<port>`. Launch it in its own
console, then start cpmemu with `D7A = on` in your profile and
make the CPU touch ports 18-1F (the D+7A range). Every byte
cpmemu sends will appear as a hex dump.

Quit with **Ctrl-C**.

## What's next

| Phase | Adds                                                  |
|-------|-------------------------------------------------------|
| C7.4  | Framed wire protocol (HELLO / RESET / DIGITAL_OUT / ANALOG_OUT / PCM_SAMPLE / etc.) |
| C7.5  | SDL3 audio device — DAC channels mix and play live. **Milestone: MUSIC.COM with CPU_SPEED=4 sounds right.** |
| C7.6  | Digital-port widget (8 LEDs + 8 toggle buttons).      |
| C7.7  | Analog-input sliders (7 channels feeding ADC reads).  |
