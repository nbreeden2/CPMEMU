<#
.SYNOPSIS
    Build the CPMEMU runtime (end-user) package from the dev repo.

.DESCRIPTION
    Stages the allow-listed artifacts named in manifest.psd1 into
    dist\cpmemu-<version>-win64\, generates the launchers / LICENSES /
    VERSION, copies packaging\CHANGELOG.md, and (by default) zips the result.

    The packager STAGES pre-built artifacts. It does not build them - if
    something listed in the manifest is missing, it aborts and tells you which
    build.bat to run. Nothing is picked up implicitly, so the package can't
    drift from the manifest.

    The version comes from CPMEMU_VERSION in cpmemu\src\config.h - the same
    string the emulator prints - so the zip can't disagree with the binary.
    packaging\CHANGELOG.md must have a "## <version>" section for it.

.PARAMETER NoZip
    Stage only; skip creating the .zip.

.PARAMETER KeepStaging
    Keep the staging folder (default: kept anyway; the zip is built from it).

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File packaging\make-dist.ps1
#>
[CmdletBinding()]
param(
    [switch] $NoZip
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# --- Locate repo root (this script lives in <repo>\packaging\) -------------
$PackagingDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoRoot     = Split-Path -Parent $PackagingDir

# --- Version: CPMEMU_VERSION in config.h is the single source --------------
$ConfigH = Join-Path $RepoRoot 'cpmemu\src\config.h'
$vm = Select-String -LiteralPath $ConfigH -Pattern '^\s*#define\s+CPMEMU_VERSION\s+"([^"]+)"'
if (-not $vm) { throw "CPMEMU_VERSION not found in $ConfigH" }
$Version = $vm.Matches[0].Groups[1].Value

$ChangelogSrc = Join-Path $PackagingDir 'CHANGELOG.md'
if (-not (Test-Path $ChangelogSrc)) { throw "changelog not found: $ChangelogSrc" }
if (-not (Select-String -LiteralPath $ChangelogSrc -Pattern "^##\s+$([regex]::Escape($Version))\b" -Quiet)) {
    throw "packaging\CHANGELOG.md has no '## $Version' section - add one before packaging"
}

# --- Load manifest ---------------------------------------------------------
$ManifestPath = Join-Path $PackagingDir 'manifest.psd1'
if (-not (Test-Path $ManifestPath)) { throw "manifest not found: $ManifestPath" }
$Man = Import-PowerShellDataFile -Path $ManifestPath

$PkgName = "$($Man.Product)-$Version-$($Man.Arch)"
$DistDir = Join-Path $RepoRoot 'dist'
$Stage   = Join-Path $DistDir  $PkgName

Write-Host "CPMEMU packager" -ForegroundColor Cyan
Write-Host "  repo    : $RepoRoot"
Write-Host "  package : $PkgName"
Write-Host ""

# --- Helpers ---------------------------------------------------------------
function Src([string]$rel) { Join-Path $RepoRoot ($rel -replace '/', '\') }
function Dst([string]$rel) { Join-Path $Stage    ($rel -replace '/', '\') }

function Ensure-Dir([string]$path) {
    $d = Split-Path -Parent $path
    if ($d -and -not (Test-Path $d)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }
}

# --- Pre-flight: verify every required source exists ------------------------
$missing = New-Object System.Collections.Generic.List[string]

foreach ($f in $Man.Files) {
    if (-not (Test-Path (Src $f.Src))) { $missing.Add($f.Src) }
}
foreach ($d in $Man.Dirs) {
    if (-not (Test-Path (Src $d.Src))) { $missing.Add("$($d.Src)\  (folder)") }
}
foreach ($n in $Man.Roms.Names) {
    if (-not (Test-Path (Src "$($Man.Roms.From)/$n"))) { $missing.Add("$($Man.Roms.From)/$n") }
}
foreach ($n in $Man.Profiles.Names) {
    if (-not (Test-Path (Src "$($Man.Profiles.From)/$n"))) { $missing.Add("$($Man.Profiles.From)/$n") }
}
$disksFrom = Src $Man.Disks.From
if (-not (Test-Path $disksFrom)) {
    $missing.Add("$($Man.Disks.From)\  (disk corpus folder)")
} elseif (-not (Test-Path (Join-Path $disksFrom 'FIF\diskmap.json'))) {
    $missing.Add("$($Man.Disks.From)\FIF\diskmap.json")
}
foreach ($n in $Man.Carts.Names) {
    if (-not (Test-Path (Src "$($Man.Carts.From)/$n"))) { $missing.Add("$($Man.Carts.From)/$n") }
}
foreach ($n in $Man.Tapes.Names) {
    if (-not (Test-Path (Src "$($Man.Tapes.From)/$n"))) { $missing.Add("$($Man.Tapes.From)/$n") }
}
foreach ($n in $Man.Docs.Names) {
    if (-not (Test-Path (Src "$($Man.Docs.From)/$n"))) { $missing.Add("$($Man.Docs.From)/$n") }
}
foreach ($b in 'GameNight.bat', 'Christmas.bat') {
    if (-not (Test-Path (Src "cpmemu/$b"))) { $missing.Add("cpmemu/$b") }
}
foreach ($n in $Man.ProgramManuals.Names) {
    if (-not (Test-Path (Src "$($Man.ProgramManuals.From)/$n"))) { $missing.Add("$($Man.ProgramManuals.From)/$n") }
}
# HTML copies of the docs are made by packaging\md2html.py: needs Python with
# markdown-it-py + mdit-py-plugins. Checked here, before the stage is wiped.
$Md2Html = Join-Path $PackagingDir 'md2html.py'
$pyOk = $false
try {
    $null = & python -c "import markdown_it, mdit_py_plugins" 2>&1
    $pyOk = ($LASTEXITCODE -eq 0)
} catch { $pyOk = $false }
if (-not $pyOk) { $missing.Add("python + markdown-it-py + mdit-py-plugins (for HTML docs: python -m pip install markdown-it-py mdit-py-plugins)") }
$Sys32 = Join-Path $env:WINDIR 'System32'
foreach ($n in $Man.VcRuntime) {
    if (-not (Test-Path (Join-Path $Sys32 $n))) { $missing.Add("System32\$n") }
}

if ($missing.Count -gt 0) {
    Write-Host "ABORT - missing sources (build them first):" -ForegroundColor Red
    $missing | ForEach-Object { Write-Host "  - $_" -ForegroundColor Red }
    Write-Host ""
    Write-Host "Build hints:" -ForegroundColor Yellow
    Write-Host "  cpmemu.exe .......... cpmemu\build.bat"
    Write-Host "  *-display .......... each dir's build.bat"
    Write-Host "  sound-player.exe .... sound-player\build-exe.bat"
    Write-Host "  profile-editor.exe .. profile-editor\build.bat"
    Write-Host "  frontpanel-display .. frontpanel-display\build.bat"
    throw "packaging aborted: $($missing.Count) missing source(s)."
}

# --- Staleness guard: profile-editor.exe embeds its UI at build time, so an
#     exe older than src\ or ui\ ships an old editor. ----------------------------
$peExe = Src 'profile-editor/build/profile-editor.exe'
if (Test-Path $peExe) {
    $exeTime = (Get-Item $peExe).LastWriteTime
    $peSrc = @(Get-ChildItem -Path (Src 'profile-editor/src'), (Src 'profile-editor/ui') -File -ErrorAction SilentlyContinue)
    $newer = $peSrc | Where-Object { $_.LastWriteTime -gt $exeTime }
    if ($newer) {
        Write-Host "  WARNING: profile-editor.exe is OLDER than its sources. Rebuild: profile-editor\build.bat" -ForegroundColor Yellow
        $newer | ForEach-Object { Write-Host "             newer source: $($_.Name)" -ForegroundColor Yellow }
    }
}

# --- Staleness guard: frontpanel-display.exe is staged, not built here, so
#     warn if any of its sources (src\, src\fp\, src\compat\) is newer. ---
$fpExe = Src 'frontpanel-display/build/frontpanel-display.exe'
if (Test-Path $fpExe) {
    $exeTime = (Get-Item $fpExe).LastWriteTime
    $fpSrc = @(Get-ChildItem -Path (Src 'frontpanel-display/src') -Recurse -File -ErrorAction SilentlyContinue)
    $newer = $fpSrc | Where-Object { $_.LastWriteTime -gt $exeTime }
    if ($newer) {
        Write-Host "  WARNING: frontpanel-display.exe is OLDER than its sources. Rebuild: frontpanel-display\build.bat" -ForegroundColor Yellow
        $newer | ForEach-Object { Write-Host "             newer source: $($_.Name)" -ForegroundColor Yellow }
    }
}

# --- Staleness guard: the frozen sound-player.exe is NOT rebuilt here (we just
#     stage it), so warn if it predates the player sources - a stale freeze
#     would ship old behaviour (e.g. FluidSynth instead of winmm). ------------
$spExe = Src 'sound-player/dist/sound-player.exe'
if (Test-Path $spExe) {
    $exeTime = (Get-Item $spExe).LastWriteTime
    $spSrc = @(Get-ChildItem -Path (Src 'sound-player') -Filter *.py -File -ErrorAction SilentlyContinue)
    $spSrc += @(Get-ChildItem -Path (Src 'sound-player') -Filter *.spec -File -ErrorAction SilentlyContinue)
    $newer = $spSrc | Where-Object { $_.LastWriteTime -gt $exeTime }
    if ($newer) {
        Write-Host "  WARNING: sound-player.exe ($($exeTime.ToString('yyyy-MM-dd HH:mm'))) is OLDER than its sources -" -ForegroundColor Yellow
        Write-Host "           likely a stale freeze. Rebuild: sound-player\build-exe.bat, then re-run this packager." -ForegroundColor Yellow
        $newer | ForEach-Object { Write-Host "             newer source: $($_.Name) ($($_.LastWriteTime.ToString('yyyy-MM-dd HH:mm')))" -ForegroundColor Yellow }
    }
}

# --- Clean + create staging ------------------------------------------------
# Companion windows remember their place in <program>.window beside the
# exe. Testing from the staging folder writes them here; hold them aside
# so a rebuild keeps the layout, and put them back after the zip (they
# never ship).
$keptWindows = @{}
if (Test-Path $Stage) {
    Get-ChildItem -LiteralPath $Stage -Filter '*.window' -File -ErrorAction SilentlyContinue |
        ForEach-Object { $keptWindows[$_.Name] = [IO.File]::ReadAllBytes($_.FullName) }
}
# Empty it rather than delete it: a window open in the folder (Explorer, a
# console) locks the folder itself but not what is in it.
if (Test-Path $Stage) { Get-ChildItem -LiteralPath $Stage -Force | Remove-Item -Recurse -Force }
New-Item -ItemType Directory -Force -Path $Stage | Out-Null

$copied = 0
function Copy-One($src, $dst) {
    Ensure-Dir $dst
    Copy-Item -LiteralPath $src -Destination $dst -Force
    $script:copied++
}

# --- Verbatim files --------------------------------------------------------
Write-Host "Staging files..."
foreach ($f in $Man.Files) { Copy-One (Src $f.Src) (Dst $f.Dst) }

# --- Whole folders ----------------------------------------------------------
foreach ($d in $Man.Dirs) {
    $dd = Dst $d.Dst
    New-Item -ItemType Directory -Force -Path $dd | Out-Null
    Copy-Item -Path (Join-Path (Src $d.Src) '*') -Destination $dd -Recurse -Force
    $copied += @(Get-ChildItem -LiteralPath (Src $d.Src) -Recurse -File).Count
}

# --- VC++ runtime DLLs (from System32) -------------------------------------
foreach ($n in $Man.VcRuntime) { Copy-One (Join-Path $Sys32 $n) (Dst $n) }

# --- ROMs ------------------------------------------------------------------
foreach ($n in $Man.Roms.Names) { Copy-One (Src "$($Man.Roms.From)/$n") (Dst "rom/$n") }

# --- Profiles (verbatim; each profile now declares FIF + FIF_DISKMAP itself) -
Write-Host "Staging profiles..."
foreach ($n in $Man.Profiles.Names) {
    Copy-One (Src "$($Man.Profiles.From)/$n") (Dst "profiles/$n")
}

# --- Disks: copy the curated corpus (Disks.From) WHOLESALE, including its own
#     diskmap.json (used as-is, not generated). --------------------------------
#     Uses robocopy: it tolerates long paths that Copy-Item can't, and lets us
#     skip reserved Windows device-name files (a CP/M file named PRN/CON/AUX...
#     can't exist as a host file - it breaks Copy-Item, the .zip writer, and the
#     end user's unzip). Any such file is warned about and dropped.
Write-Host "Staging disks from $($Man.Disks.From) ..."
$disksFrom = Src $Man.Disks.From
$disksDst  = Dst 'disks'
New-Item -ItemType Directory -Force -Path $disksDst | Out-Null

$reserved = @('CON','PRN','AUX','NUL') +
            (1..9 | ForEach-Object { "COM$_" }) + (1..9 | ForEach-Object { "LPT$_" })
$bad = Get-ChildItem -LiteralPath $disksFrom -Recurse -Force -ErrorAction SilentlyContinue |
       Where-Object { -not $_.PSIsContainer -and $reserved -contains $_.BaseName.ToUpper() }
if ($bad) {
    Write-Host "  WARNING: dropping reserved-name file(s) (cannot ship on Windows):" -ForegroundColor Yellow
    $bad | ForEach-Object { Write-Host "    $($_.FullName.Substring($disksFrom.Length + 1))" -ForegroundColor Yellow }
}
$xf = @(); foreach ($r in $reserved) { $xf += $r; $xf += "$r.*" }
$null = robocopy $disksFrom $disksDst /E /XF $xf /NFL /NDL /NJH /NJS /NP /R:0 /W:0
if ($LASTEXITCODE -ge 8) { throw "robocopy failed copying disks (exit $LASTEXITCODE)" }
$global:LASTEXITCODE = 0   # robocopy's 0-7 = success; don't leak it as failure
$copied += (Get-ChildItem -LiteralPath $disksFrom).Count

# --- Carts -----------------------------------------------------------------
foreach ($n in $Man.Carts.Names) {
    Copy-Item -LiteralPath (Src "$($Man.Carts.From)/$n") -Destination (Dst "carts/$n") -Recurse -Force
    $copied++
}

# --- Tapes -----------------------------------------------------------------
foreach ($n in $Man.Tapes.Names) { Copy-One (Src "$($Man.Tapes.From)/$n") (Dst "tapes/$n") }

# --- Docs ------------------------------------------------------------------
Write-Host "Staging docs..."
foreach ($n in $Man.Docs.Names) { Copy-One (Src "$($Man.Docs.From)/$n") (Dst "docs/$n") }
foreach ($n in $Man.ProgramManuals.Names) { Copy-One (Src "$($Man.ProgramManuals.From)/$n") (Dst "docs/$n") }

# --- Extra drop-in docs (optional): copy everything in ExtraDocsFrom into
#     docs\ wholesale. Absent/empty folder = nothing to do. --------------------
if ($Man.ExtraDocsFrom) {
    $extraFrom = Src $Man.ExtraDocsFrom
    $extraFiles = @(Get-ChildItem -LiteralPath $extraFrom -Recurse -File -ErrorAction SilentlyContinue)
    if ($extraFiles.Count -gt 0) {
        Write-Host "Staging extra docs from $($Man.ExtraDocsFrom) ($($extraFiles.Count) file(s)) ..."
        New-Item -ItemType Directory -Force -Path (Dst 'docs') | Out-Null
        Copy-Item -Path (Join-Path $extraFrom '*') -Destination (Dst 'docs') -Recurse -Force
        $copied += $extraFiles.Count
    }
}

# --- LICENSES --------------------------------------------------------------
foreach ($lic in Get-ChildItem -File (Src $Man.LicensesFrom)) {
    Copy-One $lic.FullName (Dst "LICENSES/$($lic.Name)")
}

# --- Generated launchers ---------------------------------------------------
Write-Host "Generating launchers + metadata..."

$startBat = @'
@echo off
rem CPMEMU launcher. The default FIF backend (internal) serves disks in-process,
rem so nothing else needs to run. See docs\GUIDE.md for full details.
pushd "%~dp0"


rem fdcServer is NOT part of this package. Only the developer "fdcserver"
rem backend uses it; warn if the config selects that but keep going.
set "FIFMODE=internal"
if exist CPMEMU.CNF (
    for /f "tokens=1,2 delims== " %%A in ('findstr /R /I "^FIF" CPMEMU.CNF') do (
        if /I "%%A"=="FIF" set "FIFMODE=%%B"
    )
)
if /I not "%FIFMODE%"=="internal" if /I not "%FIFMODE%"=="off" (
    echo NOTE: CPMEMU.CNF selects FIF=%FIFMODE%, which needs fdcServer installed
    echo       separately. The default "internal" backend needs no server.
)

echo Starting cpmemu...
cpmemu.exe %*
popd
'@
Set-Content -LiteralPath (Dst 'start.bat') -Value $startBat -Encoding Ascii

$stopBat = @'
@echo off
rem Stop CPMEMU and its companion windows.
for %%P in (cpmemu.exe dazzler-display.exe sdi-display.exe vio-display.exe vdm-display.exe tek-display.exe d7a-player.exe sound-player.exe profile-editor.exe frontpanel-display.exe disk-display.exe) do (
    taskkill /F /IM %%P >NUL 2>&1
)
echo Stopped.
'@
Set-Content -LiteralPath (Dst 'stop.bat') -Value $stopBat -Encoding Ascii

# GameNight.bat and Christmas.bat are hand-written (COMPANIONS.md 10.2):
# cpmemu starts the companion windows itself from the profile's _AUTOSTART keys.
foreach ($b in 'GameNight.bat', 'Christmas.bat') {
    Copy-Item -LiteralPath (Src "cpmemu/$b") -Destination (Dst $b) -Force
}

# --- README (operator quickstart) ------------------------------------------
$readme = @"
CPMEMU $Version ($($Man.Arch))
==========================================

An IMSAI 8080 / S-100 / CP/M emulator. Unzip and run - nothing to install.

QUICK START
  1. Double-click start.bat (or run it from a command prompt).
  2. At the MON> prompt, boot CP/M:
         MON> GO F800
         >BO
     You land at the CP/M A> prompt.
  3. Try: DIR, then run a program (e.g. SEDIT, MBASIC on other drives).
  4. stop.bat closes everything.

CHANGING THE MACHINE
  Double-click profile-editor.exe. It opens in your web browser (on this PC
  only) and edits the profiles in profiles\: fit or remove cards, set their
  ports and connections, and check that cpmemu will start before you save.
  Then run  cpmemu.exe --profile NAME. See docs\GUIDE.md section 4.

FRONT PANEL
  frontpanel-display.exe draws a working IMSAI 8080, Altair 8800 or Cromemco
  Z-1 front panel: lights that follow the bus, and switches that run the
  machine (RUN/STOP, EXAMINE, DEPOSIT, SINGLE STEP, RESET, POWER). Every
  profile turns it on, and cpmemu opens the panel window itself:
         cpmemu.exe --profile altair
  See docs\GUIDE.md section 7.

DEMOS
  GameNight.bat - the graphics + sound showcase: cpmemu --profile GameNight.
                  cpmemu opens the Dazzler, SDI, Tek 4010, D+7A and sound
                  player windows itself and closes them when it exits.
  Christmas.bat - 52 vintage Christmas cards on the SDI, with Christmas
                  music on the sound card: cpmemu --profile Christmas.
                  The welcome text at MON> says what to type.

COMPANION WINDOWS
  A profile can have cpmemu start its display and player windows (its
  _AUTOSTART settings; the profile editor's "Start <program> with cpmemu" switch).
  Their messages go to logs\ (MON> LOG shows them).
  cpmemu --profile NAME --show-companions lists them with the commands that
  start them by hand. See docs\GUIDE.md section 4.

WHAT'S HERE
  cpmemu.exe .............. the emulator
  profile-editor.exe ...... visual editor for the profiles (opens in a browser)
  dazzler-display.exe ..... Cromemco Dazzler graphics window
  sdi-display.exe ......... Cromemco SDI colour graphics window
  vio-display.exe ......... IMSAI VIO text screen
  vdm-display.exe ......... ProcTech VDM-1 text screen
  tek-display.exe ......... Tektronix 4010 vector display
  d7a-player.exe .......... Cromemco D+7A analog/audio
  sound-player.exe ........ chiptune / SID / MIDI cartridge player
  frontpanel-display.exe .. graphical IMSAI / Altair / Z-1 front panel
  disk-display.exe ........ disk activity: drives, heads, sectors read/written
  pxsconv.exe ............. pictures to Cromemco SDI .PXS files (pxsconv -h)
  CPMEMU.CNF .............. main configuration (see docs\GUIDE.md section 5)
  profiles\ ............... alternate configs: run  cpmemu.exe --profile NAME
  disks\ .................. CP/M disk images + diskmap.json (drive letters)
  rom\ .................... boot ROM / monitor images
  panels\ ................. front panel artwork, layouts and sounds
  docs\ .................. full manual (start with GUIDE.md) + card references;
                            every .md also comes as .html - open docs\index.html
                            in a web browser for the lot
  LICENSES\ .............. licenses and credits for bundled components

DISKS
  Drives are served in-process by the built-in disk core (FIF=internal in
  CPMEMU.CNF) - no separate disk server needed. Advanced users can switch to
  the developer fdcServer backend; see docs\GUIDE.md section 6.

CPMEMU is free of charge for non-commercial use. See LICENSES\.
"@
Set-Content -LiteralPath (Dst 'README.txt') -Value $readme -Encoding Ascii

# --- VERSION + CHANGELOG ---------------------------------------------------
Set-Content -LiteralPath (Dst 'VERSION') -Value $Version -Encoding Ascii

Copy-Item -LiteralPath $ChangelogSrc -Destination (Dst 'CHANGELOG.md') -Force

# --- HTML copies of the docs -----------------------------------------------
#     Each staged .md gets a .html beside it (links between them kept
#     relative), plus docs\index.html listing them. GUIDE first.
Write-Host "Generating HTML docs..."
$mdStaged = @()
foreach ($n in $Man.Docs.Names) { if ($n -like '*.md') { $mdStaged += Dst "docs/$n" } }
foreach ($n in $Man.ProgramManuals.Names) { if ($n -like '*.md') { $mdStaged += Dst "docs/$n" } }
$mdStaged += Dst 'CHANGELOG.md'
$null = & python $Md2Html --beside --index @mdStaged
if ($LASTEXITCODE -ne 0) { throw "md2html.py failed (exit $LASTEXITCODE)" }
$copied += $mdStaged.Count + 1

# --- Normalize pre-1980 timestamps -----------------------------------------
# The ZIP format can't represent dates before 1980; some disk-image files carry
# CP/M-era (or epoch) timestamps that make Compress-Archive throw. Clamp them.
$zipEpoch = Get-Date '1980-01-01 00:00:00'
Get-ChildItem -Recurse -Force $Stage | ForEach-Object {
    try { if ($_.LastWriteTime -lt $zipEpoch) { $_.LastWriteTime = $zipEpoch } } catch {}
}

# --- Zip -------------------------------------------------------------------
$stageItems = Get-ChildItem -Recurse -File $Stage
$totalBytes = ($stageItems | Measure-Object -Property Length -Sum).Sum
$mb = [math]::Round($totalBytes / 1MB, 1)

Write-Host ""
Write-Host "Staged $($stageItems.Count) files, $mb MB -> $Stage" -ForegroundColor Green

if (-not $NoZip) {
    $zip = Join-Path $DistDir "$PkgName.zip"
    if (Test-Path $zip) { Remove-Item -Force $zip }
    Write-Host "Zipping -> $zip ..."
    Compress-Archive -Path (Join-Path $Stage '*') -DestinationPath $zip -Force
    $zmb = [math]::Round((Get-Item $zip).Length / 1MB, 1)
    Write-Host "Wrote $zip ($zmb MB)" -ForegroundColor Green
}

# Window places held aside at the start come back now, after the zip.
foreach ($k in $keptWindows.Keys) {
    [IO.File]::WriteAllBytes((Join-Path $Stage $k), $keptWindows[$k])
}

Write-Host ""
Write-Host "Done." -ForegroundColor Cyan
