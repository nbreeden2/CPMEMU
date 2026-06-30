# ADC stream monitors

Two host-side CMD tools for watching the live serial stream from the
**adc10-f103-firmware** board (the STM32F103 / LC-ADC-F103C8 10-channel 12-bit
USB ADC, sold as JESSINIE / NOYITO / DAOKI / Lazmin). They decode the firmware's
`A5 5A` binary frames and print all ten channels live in the terminal.

Wire format is the firmware repo's contract:
`D:\VisualStudio\adc10-f103-firmware\PROTOCOL.md` (23-byte frame =
`A5 5A` + 10x uint16 little-endian codes 0..4095 + 8-bit sum checksum, ~140 Hz).

These are bench/diagnostic tools. They are the host-side reference for the
math the future `d7a-player --serial` bridge will use to feed live analog input
into the emulated Cromemco D+7A card (`cromemco_d7a_card.c`).

## The two scripts

| Run from CMD | Shows |
|--------------|-------|
| `adcmon.bat COMx [baud]`     | Raw reading: 12-bit code + volts (`code * 3.3/4096`), 0-3.3 V unipolar, with a 0..full-scale bar. |
| `adcmon-d7a.bat COMx [baud]` | D+7A view: the same input remapped to what the emulated D+7A reports on an `IN` - signed 8-bit two's complement, 20 mV/step, -2.56..+2.54 V, with a centered gauge. |

Baud defaults to `115200` (8N1). Press **Ctrl-C** to quit; the port is closed
on exit.

Each `.bat` is just a CMD launcher for the matching `.ps1`, which does the work
via .NET `System.IO.Ports.SerialPort` (built into Windows - no pyserial needed).
You can also run the PowerShell directly:

```
powershell -NoProfile -ExecutionPolicy Bypass -File adcmon.ps1     -Port COM8
powershell -NoProfile -ExecutionPolicy Bypass -File adcmon-d7a.ps1 -Port COM8
```

## D+7A scaling (adcmon-d7a)

A **span-to-span remap, not a voltmeter** - the displayed volts are the D+7A
scale, not the actual pin voltage:

```
byte = floor((code12 - 2048) / 16)   clamped to [-128, +127]   ; = (code12 - 2048) >> 4
d7a_volts = byte * 0.020
```

| ADC input      | code12 | D+7A byte | D+7A volts | gauge        |
|----------------|--------|-----------|------------|--------------|
| 0.00 V         | 0      | -128 (80h)| -2.560 V   | far left     |
| ~1.65 V (mid)  | 2048   | 0   (00h) |  0.000 V   | centered     |
| 3.30 V         | 4095   | +127 (7Fh)| +2.540 V   | far right    |

This matches the **JS-1 joystick model**: a joystick that sweeps 0.0..3.3 V
reads as centered = ~0 V, far-left = ~-2.56 V, far-right = ~+2.54 V - the same
approach used by the High Nibble IMSAI 8080 emulator's D+7A emulation.

## Troubleshooting

- **No frames / "NO valid frames":** wrong COM port, board still in the
  bootloader (set BOOT0 = LOW and power-cycle to run), wrong baud, or another
  program owns the port. The CH340 re-enumerates on power-cycle, so the port
  number can change - check Device Manager.
- **Bad-checksum count climbing:** noisy/late bytes; the parser resyncs on the
  next `A5 5A` automatically. A few at startup is normal.
- Inputs are a bare **0-3.3 V unipolar** front-end - do not exceed that range.
