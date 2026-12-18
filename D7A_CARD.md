# CPMEMU Cromemco D+7A I/O

The Cromemco **D+7A I/O** is an S-100 card that connects the CPU to
the analog world. It has one 8-bit digital port, 7 analog inputs
(ADCs) and 7 analog outputs (DACs). On real machines the analog
outputs made music and speech (DACs into a mixer and speaker), and
the inputs read joysticks, paddles and lab sensors.

In cpmemu the card is `cromemco_d7a_card.c`. The sound, the digital
lights and switches, and the input sliders live in a separate program,
`d7a-player.exe`. The card sends every port write to the player over
TCP, and the player sends back what the program should read.

New to the card? Start with the [Quick start](#quick-start). The
numbered sections after it are the reference.

---

## Quick start

1. **Turn the card on in a profile.** It is off by default, and the
   CPU must run at a fixed clock or the audio plays at the wrong
   pitch:

   ```ini
   CPU_SPEED     = 4      ; 4 MHz - the speed the period programs expect
   D7A           = on     ; card at ports 18-1F
   D7A_AUTOSTART = on     ; cpmemu starts d7a-player.exe for you
   ```

   The shipped **GameNight** profile has these lines already:

   ```
   cpmemu --profile GameNight
   ```

2. **The player.** With `D7A_AUTOSTART = on`, cpmemu starts
   `d7a-player.exe 13753`. To start it by hand instead, run it in the
   cpmemu folder before you start cpmemu. It reads `d7a-player.cnf`
   from beside the exe (see [§6](#6-the-d7a-player-program)).

3. **Play music.** In GameNight, drive C: is the `music` disk. Boot
   CP/M and run the player program on one of the `.MUS` files:

   ```
   MON> GO F800
   >BO
   A>C:
   C>PLAYZ80 BACH1.MUS
   ```

   PLAYZ80 asks a few questions first ("Do you want to change the
   starting parameters?", "How many repetitions ?"). The
   `hd-MUSIC.unpacked` disk holds Bach's *Art of Fugue* for the same
   player. Its `README.TXT` explains it: `PLAYZ80 CNT1.MUS`, or
   `PLAYZ80 CNT1.MUS /Q` for no questions.

4. **Speech.** `sam.unpacked` holds SAM, a text-to-speech program.
   It isn't mounted in GameNight, so put it on a drive at `MON>`
   before you boot:

   ```
   MON> FIF MOUNT C sam.unpacked
   MON> GO F800
   >BO
   A>C:SAY HELLO
   ```

   `FIF MOUNT` saves the change in `disks\FIF\diskmap.json`, so C:
   stays `sam.unpacked` until you mount `music.unpacked` there again.
   `README.TXT` on the SAM disk lists SAY's options.

---

## Contents

1. [Configuration](#1-configuration)
2. [Port map](#2-port-map)
3. [Byte format](#3-byte-format)
4. [Timing](#4-timing)
5. [What the card does with each access](#5-what-the-card-does-with-each-access)
6. [The d7a-player program](#6-the-d7a-player-program)
7. [Wire protocol](#7-wire-protocol)

---

## 1. Configuration

| Key | Default | Meaning |
|---|---|---|
| `D7A` | `off` | Install the card. |
| `D7A_BASE` | `18` | First port, hex (digital port; A1-A7 follow at +1..+7). `D7A_PORT_BASE` is another name for the same key. |
| `D7A_HOST` | `127.0.0.1` | Host where d7a-player listens. |
| `D7A_PORT_TCP` | `13753` | TCP port where d7a-player listens. |
| `D7A_DIG_IN_DEFAULT` | `00` | What the digital input port reads while no player is connected (hex). |
| `D7A_AUTOSTART` | `off` | `on` = cpmemu starts d7a-player.exe for you. |
| `CPU_SPEED` | `0` (unlimited) | Set it to `4`. See [§4](#4-timing). |

At startup the card prints:

```
d7a: port base=18 player=127.0.0.1:13753 (will connect lazily)
```

If `CPU_SPEED` is 0 (unlimited), it also warns:

```
d7a: CPU_SPEED is unlimited - analog port timing will be wrong.
     For real-time audio set CPU_SPEED = 4 in your profile.
```

The card still works at any speed; only the audio pitch and the
program's timing are wrong. `MON> CARDS` lists the card as
`Cromemco D+7AIO`.

---

## 2. Port map

The card uses eight ports in a row. For the default base `18h`:

| Port | OUT | IN |
|------|-----|----|
| 18h  | Digital output byte (8 lines) | Digital input byte (8 lines) |
| 19h  | DAC A1 | ADC A1 |
| 1Ah  | DAC A2 | ADC A2 |
| 1Bh  | DAC A3 | ADC A3 |
| 1Ch  | DAC A4 | ADC A4 |
| 1Dh  | DAC A5 | ADC A5 |
| 1Eh  | DAC A6 | ADC A6 |
| 1Fh  | DAC A7 | ADC A7 |

Each analog port has two separate meanings. An OUT sets that
channel's DAC, and an IN reads that channel's ADC. The digital port
is the same: what you write to the output latch does not change what
you read from the input lines.

The card has no control register. On a real card the voltage range
and similar settings are jumpers.

---

## 3. Byte format

On the real card each analog channel is jumpered for one of two
ranges:

- **Bipolar** (the usual one): **two's complement**, -2.56 V to
  +2.54 V, 20 mV a step. `00` = 0 V, `7F` = +2.54 V,
  `80` = -2.56 V, `FF` = -20 mV.
- **Unipolar**: unsigned, 0 V (`00`) to +5 V (`FF`).

cpmemu has no voltages. The byte only matters to d7a-player, which
turns it into sound (`dac_mode`) and shows the input sliders in
bipolar form, with the slider's centre at `00`.

---

## 4. Timing

**The CPU clock is the sample clock.** A period audio program
writes samples in a loop, and the loop's length in CPU cycles sets
the pitch. At `CPU_SPEED = 0` (unlimited) the loop runs far too fast.
Set `CPU_SPEED = 4` for the 4 MHz the Cromemco programs were written
for.

**Settling wait.** On the real card every analog access holds the
CPU for about 5 µs while the DAC settles or the ADC converts. cpmemu
adds **20 T-states** to every IN or OUT on ports A1-A7 (base+1 to
base+7). That is 5 µs at 4 MHz. The digital port has no extra wait.
So `OUT (19h),A` takes 11 + 20 = 31 T-states.

---

## 5. What the card does with each access

| Access | What happens |
|---|---|
| OUT to the digital port | Stores the byte and sends `DIGITAL_OUT` to the player. |
| OUT to A1-A7 | 20 wait states; stores the byte and sends `ANALOG_OUT(channel, byte)`. |
| IN from the digital port | Returns the last value the player sent (its 8 input buttons), or `D7A_DIG_IN_DEFAULT` while no player is connected. |
| IN from A1-A7 | 20 wait states; returns the last value the player sent for that channel, or `80` while no player is connected. |
| Player not running | Writes are dropped. The card tries to connect at most every 2 seconds and never blocks the CPU while it does. |
| Player connects | The card sends `HELLO`, the digital output byte and all seven DAC bytes, so the player starts in step. |
| Player disconnects | Inputs go back to their defaults (`D7A_DIG_IN_DEFAULT`, and `80` on A1-A7). |
| `MON> RESET` | Digital out = `00` and all DACs = `80`. The card sends `RESET` and the new values to the player. |
| `MON> SAVE` / `RESTORE` | The snapshot holds the digital out/in bytes and the 7 DAC and 7 ADC bytes. On restore the output values are resent to the player. |

The `80` that A1-A7 read while no player is connected is -2.56 V in
bipolar form, not 0 V (see [§3](#3-byte-format)). The player's
sliders start at `00`.

---

## 6. The d7a-player program

```
d7a-player.exe [--beep] [--verbose|-v] [--tone] [--serial COMx[:BAUD]] [port]
```

| Option | Meaning |
|---|---|
| `port` | TCP port to listen on (default 13753). |
| `--verbose`, `-v` | Also log every `ANALOG_OUT` (the other messages are always logged), and every 2 seconds print the message rate and the audio sample rate. |
| `--beep` | Play a short beep at startup (an audio check). |
| `--tone` | Play a steady 440 Hz test tone instead of the card's output. |
| `--serial COMx[:BAUD]` | Drive the seven analog inputs from a live ADC board on a serial port (default 115200 baud). The stream takes over the sliders. On Linux name the device, for example `--serial /dev/ttyACM0` (you need to be in the `dialout` group). |

The player's window has three parts:

- **OUT LEDs**: the 8 digital output lines.
- **IN buttons**: click to change the 8 digital input lines. Each
  change is sent to the card at once.
- **ADC sliders**: drag to set A1-A7. Each change is sent to the
  card.

The window reopens where you last left it.

### Audio

Audio is **event-driven**. Each `ANALOG_OUT` to a channel in the mix
makes one mixed sample, which goes to the PC's audio device. So the
playback rate has to match the rate at which the program writes. Set
`sample_rate` to that rate. With `--verbose` the console prints a
line like `[rx: N msgs (R Hz)  audio: N samples (R Hz, want S)]`
every 2 seconds.

### d7a-player.cnf

The player reads `d7a-player.cnf` from beside `d7a-player.exe`. If
the file is missing it uses the built-in defaults. Lines are
`key = value`, and `#` or `;` starts a comment. The shipped file sets
the values in the "Shipped" column:

| Key | Built-in default | Shipped | Meaning |
|---|---|---|---|
| `audio_left` | `1, 3` | `1, 3` | DAC channels (1-7) that make the left output. Leave it empty to turn that side off. |
| `audio_right` | `1, 3` | `1, 3` | The same for the right output. |
| `audio_format` | `avg` | `hi_lo` | `avg`: average the listed channels, each one an 8-bit voice (a passive mixer). `hi_lo`: two channels make one signed 16-bit sample; the first is the LOW byte and the second the HIGH byte. |
| `dac_mode` | `bipolar` | `bipolar` | How `avg` reads each byte: `bipolar` = two's complement (silence `00`), `unipolar` = offset binary (silence `80`). |
| `sample_rate` | `8000` | `22000` | Playback rate in Hz (1000-192000). Make it match the program's write rate. The shipped file suggests about 22000 for PLAYZ80 and about 6500 for SAY. |
| `audio_buffer_ms` | `50` | `50` | Audio buffer size in ms (1-5000). |
| `audio_lowpass_hz` | `off` | `off` | One-pole low-pass filter cutoff in Hz, or `off`. |
| `show_widget` | `on` | `on` | `off` = no window, audio only. |
| `serial_mode` | `bipolar` | `bipolar` | `--serial` only: how a 12-bit 0-3.3 V reading becomes a byte. `bipolar` = centred on `00`; `unipolar` = `00`..`7F`. |
| `serial_map` | `0, 1, 2, 3, 4, 5, 6` | same | `--serial` only: which ADC board channel (0-9) feeds each of A1..A7. |

For a non-audio program (control or measurement), set
`audio_left =` and `audio_right =` to nothing. The LEDs, buttons and
sliders still work.

---

## 7. Wire protocol

cpmemu connects to the player (default `127.0.0.1:13753`). Each frame
has a **big-endian** length, which counts the type byte plus the
payload:

```
[u16 BE length][u8 type][payload]
```

| Type | Name        | Direction       | Payload |
|------|-------------|-----------------|---------|
| 01   | RESET       | cpmemu → player | none: clear all state |
| 02   | DIGITAL_OUT | cpmemu → player | u8 byte |
| 03   | DIGITAL_IN  | player → cpmemu | u8 byte |
| 04   | ANALOG_OUT  | cpmemu → player | u8 channel (1-7), u8 byte |
| 05   | ANALOG_IN   | player → cpmemu | u8 channel (1-7), u8 byte |
| 06   | HELLO       | both            | u16 BE protocol version (1) |

The wire carries raw DAC bytes, not audio. All mixing happens in the
player, so changing the mix means editing `d7a-player.cnf`, not
cpmemu. Frames longer than 64 bytes are treated as an error, and the
connection is closed.
