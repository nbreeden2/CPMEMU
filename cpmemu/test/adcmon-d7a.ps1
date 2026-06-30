<#
  adcmon-d7a.ps1 - live decoder for the adc10-f103-firmware binary stream,
  presented as Cromemco D+7A I/O analog-input values.

  Same wire protocol as adcmon.ps1 (A5 5A 23-byte frames; see
  D:\VisualStudio\adc10-f103-firmware\PROTOCOL.md), but instead of showing the
  raw 0-3.3 V reading it remaps each channel into what the emulated D+7A would
  hand the CPU on an IN: a SIGNED 8-bit two's-complement byte, 20 mV per step,
  range -2.56 V (80h) .. +2.54 V (7Fh).

  This is a SPAN-TO-SPAN remap, not a voltmeter:
      0-3.3 V ADC span  ->  -128..+127 D+7A code range
      ADC midpoint ~1.65 V  ->  0  (0.00 V, "centered")
      0.00 V  -> -128 (-2.56 V, "far left")
      3.30 V  -> +127 (+2.54 V, "far right")

  Mapping (matches code8 = (code12 - 2048) >> 4, arithmetic shift):
      byte = floor((code12 - 2048) / 16),  clamped to [-128, +127]
      d7a_volts = byte * 0.020

  This mirrors the JS-1 joystick model the host-side d7a-player --serial bridge
  will use to feed cromemco_d7a_card.c. Run it from CMD via adcmon-d7a.bat.

  Usage:
    powershell -NoProfile -ExecutionPolicy Bypass -File adcmon-d7a.ps1 -Port COM8 [-Baud 115200]
#>
param(
    [Parameter(Mandatory = $true)] [string] $Port,
    [int] $Baud = 115200
)

$ErrorActionPreference = 'Stop'

# --- protocol constants (see PROTOCOL.md) ---
$SYNC_HI = 0xA5
$SYNC_LO = 0x5A
$FRAME   = 23          # 2 sync + 10*2 sample + 1 checksum
$NCH     = 10
$PINS    = @('PA0','PA1','PA2','PA3','PA4','PA5','PA6','PA7','PB0','PB1')
$LSB_V   = 0.020       # D+7A: 20 mV per step

$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, ([System.IO.Ports.Parity]::None), 8, ([System.IO.Ports.StopBits]::One)
$sp.Handshake   = [System.IO.Ports.Handshake]::None
$sp.ReadTimeout = 200

try {
    $sp.Open()
}
catch {
    Write-Host "ERROR: could not open $Port at $Baud baud." -ForegroundColor Red
    Write-Host "       $($_.Exception.Message)"
    Write-Host "       Check the port name (Device Manager), that the board is in RUN mode"
    Write-Host "       (BOOT0 = LOW, not the bootloader), and that nothing else owns the port."
    exit 1
}

Write-Host "adcmon-d7a - $Port @ $Baud 8N1   (D+7A view: signed 8-bit, 20 mV/step)" -ForegroundColor Cyan
Write-Host "  remap: 0-3.3V ADC -> -2.56..+2.54V   center ~1.65V = 0V   (Ctrl-C to quit)"
Write-Host "  chan        adc   d7a hex   d7a V   gauge (| = 0V center)"
Write-Host ("-" * 70)

# Reserve a block of lines for the dashboard, remember where it starts.
$canPos = $true
try { $anchor = [Console]::CursorTop } catch { $canPos = $false; $anchor = 0 }
for ($i = 0; $i -lt ($NCH + 2); $i++) { Write-Host "" }

$buf  = New-Object System.Collections.Generic.List[byte]
$tmp  = New-Object byte[] 1024
$latest = $null
$good = 0; $bad = 0
$sw   = [System.Diagnostics.Stopwatch]::StartNew()
$rateSw = [System.Diagnostics.Stopwatch]::StartNew()
$rateGood = 0; $hz = 0.0

# Build a centered gauge: 21 cells, '|' at the middle, '#' filling toward
# the sign of the value. Far-left = -128, center = 0, far-right = +127.
function Gauge {
    param([int] $byteVal)
    $half = 10
    $pos  = [int][math]::Round($byteVal / 128.0 * $half)   # -10..+10
    if ($pos -gt $half)  { $pos = $half }
    if ($pos -lt -$half) { $pos = -$half }
    $g = New-Object char[] (2 * $half + 1)
    for ($i = 0; $i -lt $g.Length; $i++) { $g[$i] = ' ' }
    $g[$half] = '|'
    if ($pos -ge 0) { for ($k = 1; $k -le $pos;  $k++) { $g[$half + $k] = '#' } }
    else            { for ($k = 1; $k -le -$pos; $k++) { $g[$half - $k] = '#' } }
    return (-join $g)
}

function Render {
    param($latest, $good, $bad, $hz, $anchor, $canPos, $PINS, $LSB_V, $NCH)
    $lines = @()
    if ($null -ne $latest) {
        for ($c = 0; $c -lt $NCH; $c++) {
            $code = $latest[$c]
            $b = [int][math]::Floor(($code - 2048) / 16.0)   # signed 8-bit, = (code-2048)>>4
            if ($b -gt 127)  { $b = 127 }
            if ($b -lt -128) { $b = -128 }
            $volts = $b * $LSB_V
            $hex   = '{0:X2}h' -f ($b -band 0xFF)
            $gauge = Gauge $b
            $lines += ("  CH{0} ({1}) {2,5}  {3,5} {4}  {5,6:F3} V  [{6}]" -f `
                        $c, $PINS[$c], $code, $b, $hex, $volts, $gauge)
        }
    } else {
        for ($c = 0; $c -lt $NCH; $c++) {
            $lines += ("  CH{0} ({1})  ----   ---- ---h   ----- V  [waiting...]" -f $c, $PINS[$c])
        }
    }
    $lines += ""
    $lines += ("  frames: {0} good, {1} bad-checksum   ~{2:F0} Hz" -f $good, $bad, $hz)

    if ($canPos) {
        try {
            [Console]::SetCursorPosition(0, $anchor)
            foreach ($l in $lines) { Write-Host ($l.PadRight([Console]::WindowWidth - 1)) }
            return
        } catch { }
    }
    foreach ($l in $lines) { Write-Host $l }
}

try {
    while ($true) {
        # --- read whatever is available ---
        $n = 0
        try { $n = $sp.Read($tmp, 0, $tmp.Length) } catch [TimeoutException] { $n = 0 }
        for ($k = 0; $k -lt $n; $k++) { $buf.Add($tmp[$k]) }

        # --- parse frames out of the buffer ---
        $i = 0
        while (($buf.Count - $i) -ge $FRAME) {
            if ($buf[$i] -eq $SYNC_HI -and $buf[$i + 1] -eq $SYNC_LO) {
                $sum = 0
                for ($k = 2; $k -le 21; $k++) { $sum += $buf[$i + $k] }
                if (($sum -band 0xFF) -eq $buf[$i + 22]) {
                    $vals = New-Object int[] $NCH
                    for ($c = 0; $c -lt $NCH; $c++) {
                        $lo = $buf[$i + 2 + 2 * $c]
                        $hi = $buf[$i + 2 + 2 * $c + 1]
                        $vals[$c] = $lo + ($hi * 256)   # little-endian, 12-bit
                    }
                    $latest = $vals
                    $good++; $rateGood++
                    $i += $FRAME
                    continue
                }
                else { $bad++; $i++ }      # bad checksum: skip a byte, re-hunt
            }
            else { $i++ }                  # not a sync pair: advance
        }
        if ($i -gt 0) { $buf.RemoveRange(0, $i) }
        if ($buf.Count -gt 8192) { $buf.RemoveRange(0, $buf.Count - $FRAME) }  # runaway guard

        # --- frame-rate estimate ---
        if ($rateSw.Elapsed.TotalSeconds -ge 1.0) {
            $hz = $rateGood / $rateSw.Elapsed.TotalSeconds
            $rateGood = 0; $rateSw.Restart()
        }

        # --- redraw the dashboard ~10x/sec ---
        if ($sw.Elapsed.TotalMilliseconds -ge 100) {
            Render -latest $latest -good $good -bad $bad -hz $hz -anchor $anchor -canPos $canPos -PINS $PINS -LSB_V $LSB_V -NCH $NCH
            $sw.Restart()
        }

        if ($n -eq 0) { Start-Sleep -Milliseconds 5 }
    }
}
finally {
    if ($sp.IsOpen) { $sp.Close() }
    Write-Host ""
    Write-Host "port closed."
}
