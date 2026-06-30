<#
  adcmon.ps1 - live decoder for the adc10-f103-firmware binary stream.

  Opens the board's COM port (115200 8N1), resyncs on the A5 5A frame marker,
  verifies the 23-byte frame checksum, and prints the 10 decoded channels
  (raw 12-bit code + volts) as a live-updating dashboard.

  This is the PowerShell sibling of the firmware repo's tools/verify_stream.py
  and follows the same contract as its wire spec:
  D:\VisualStudio\adc10-f103-firmware\PROTOCOL.md. Run it from CMD via adcmon.bat.

  Usage:
    powershell -NoProfile -ExecutionPolicy Bypass -File adcmon.ps1 -Port COM8 [-Baud 115200] [-Vref 3.3]
#>
param(
    [Parameter(Mandatory = $true)] [string] $Port,
    [int]    $Baud = 115200,
    [double] $Vref = 3.3
)

$ErrorActionPreference = 'Stop'

# --- protocol constants (see ../PROTOCOL.md) ---
$SYNC_HI   = 0xA5
$SYNC_LO   = 0x5A
$FRAME     = 23          # 2 sync + 10*2 sample + 1 checksum
$NCH       = 10
$PINS      = @('PA0','PA1','PA2','PA3','PA4','PA5','PA6','PA7','PB0','PB1')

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

Write-Host "adcmon - $Port @ $Baud 8N1, Vref=$Vref V   (Ctrl-C to quit)" -ForegroundColor Cyan
Write-Host ("-" * 52)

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

function Render {
    param($latest, $good, $bad, $hz, $anchor, $canPos, $PINS, $Vref, $NCH)
    $lines = @()
    if ($null -ne $latest) {
        for ($c = 0; $c -lt $NCH; $c++) {
            $code  = $latest[$c]
            $volts = $code * $Vref / 4096.0
            $bars  = [int]($code * 20 / 4096)
            $bar   = ('#' * $bars).PadRight(20)
            $lines += ("  CH{0} ({1})  {2,4}  {3,6:F3} V  [{4}]" -f $c, $PINS[$c], $code, $volts, $bar)
        }
    } else {
        for ($c = 0; $c -lt $NCH; $c++) {
            $lines += ("  CH{0} ({1})   ----   ----- V  [waiting for frames...]" -f $c, $PINS[$c])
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
    # Fallback (redirected output / no console): just print the block.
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
            Render -latest $latest -good $good -bad $bad -hz $hz -anchor $anchor -canPos $canPos -PINS $PINS -Vref $Vref -NCH $NCH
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
