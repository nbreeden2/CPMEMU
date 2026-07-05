#
# CPMEMU runtime-package manifest (allow-list).
#
# Consumed by make-dist.ps1. Everything shipped in the end-user package is
# listed HERE - nothing is picked up implicitly, so the package can't drift
# and every file is reviewable. Paths are relative to the repo root.
#
# Layout produced: a FLAT package (all exes at the top level, one shared
# SDL3.dll) with disks/ rom/ profiles/ carts/ docs/ LICENSES/ subfolders.
#
@{
    Product = 'cpmemu'
    Arch    = 'win64'

    # --- Verbatim file copies: Src (repo-relative) -> Dst (package-relative).
    #     Every Src must exist at package time or make-dist aborts and tells
    #     you which build.bat to run.
    Files = @(
        # native emulator + companions (MSVC /MD builds)
        @{ Src = 'cpmemu/build/cpmemu.exe';                       Dst = 'cpmemu.exe' }
        @{ Src = 'dazzler-display/build/dazzler-display.exe';     Dst = 'dazzler-display.exe' }
        @{ Src = 'tek-display/build/tek-display.exe';             Dst = 'tek-display.exe' }
        @{ Src = 'd7a-player/build/d7a-player.exe';               Dst = 'd7a-player.exe' }
        @{ Src = 'splash/build/splash.exe';                       Dst = 'splash.exe' }
        # frozen Python audio player (self-contained; bundles Python + mido +
        # sidplayfp.exe). ~32 MB.
        @{ Src = 'sound-player/dist/sound-player.exe';            Dst = 'sound-player.exe' }

        # shared runtime DLLs (one copy; SDL3 = zlib license, in LICENSES/)
        @{ Src = 'dazzler-display/SDL3-3.4.4/lib/x64/SDL3.dll';   Dst = 'SDL3.dll' }

        # config + launch assets
        @{ Src = 'cpmemu/CPMEMU.CNF';                             Dst = 'CPMEMU.CNF' }
        @{ Src = 'cpmemu/emu.bmp';                                Dst = 'emu.bmp' }
        @{ Src = 'cpmemu/build/modem-phonebook.txt';             Dst = 'modem-phonebook.txt' }
        @{ Src = 'd7a-player/build/d7a-player.cnf';               Dst = 'd7a-player.cnf' }
    )

    # --- VC++ runtime DLLs: bundled next to the exes so there is NOTHING to
    #     install. Sourced from the host's System32 at package time (correct
    #     arch, always present on a dev box). Redistributable per the MS VC++
    #     redist terms.
    VcRuntime = @('vcruntime140.dll', 'msvcp140.dll')

    # --- ROMs (all; small) -> rom/
    Roms = @{
        From = 'cpmemu/build/rom'
        Names = @(
            'memon80.hex', 'basic4k.hex', 'basic8k.hex', 'basic8k-Edited.hex',
            'xybasic.hex', 'mpu-a-rom.hex', 'viofm1.hex',
            'FDCBOOT-FF00.hex', 'FDCBOOT-F800.HEX'
        )
    }

    # --- Profiles (template set) -> profiles/
    #     Staging adds "FIF_DISKMAP = ..\disks\diskmap.json" to any profile that
    #     neither sets FIF_DISKMAP nor INCLUDEs the base CNF, so every profile
    #     can find the disks under the default internal FIF backend.
    Profiles = @{
        From = 'cpmemu/profiles'
        Names = @(
            'quiet.cnf', 'dazzler.cnf', 'tek4010.cnf', 'mandel.cnf',
            'cromemco.cnf', 'comms.cnf', 'midi.cnf', 'midi2.cnf',
            'altair.cnf', 'altair63k.cnf', 'DCDD.disks.cnf',
            'DCDD.disks-63k.cnf', 'GameNight.cnf'
        )
    }

    # --- Disk corpus (showcase set) -> disks/
    #     CURATE HERE. Seeded 2026-07-04 with the bootable default + demo disks.
    Disks = @{
        From = 'cpmemu/build/disks'
        Names = @(
            'qpm22d01.unpacked',        # A: CP/M 2.2 boot
            'dazzler_graphics.unpacked',# B: Dazzler demos
            'RTRTET.unpacked',          # C: Dazzler Tetris
            'ALTAIR.unpacked',          # D: Altair disk
            'hd-sutil.unpacked',        # I: hard-disk sys utils
            'cpm3-1.unpacked',          # CP/M 3
            'cpm3-2.unpacked',
            'blox5.unpacked',           # game
            'comms.unpacked',           # BBS / comms
            'hd-tek-1.unpacked',        # Tek 4010 demos
            'hd-tek-2.unpacked',
            'plotv1.unpacked',          # HP plotter / plotting
            'dazzler.unpacked'          # more Dazzler
        )
        # diskmap.json generated from this (order preserved)
        Diskmap = @(
            @{ Drive = 'A'; Image = 'qpm22d01.unpacked' }
            @{ Drive = 'B'; Image = 'dazzler_graphics.unpacked' }
            @{ Drive = 'C'; Image = 'RTRTET.unpacked' }
            @{ Drive = 'D'; Image = 'ALTAIR.unpacked' }
            @{ Drive = 'I'; Image = 'hd-sutil.unpacked' }
        )
    }

    # --- sound-player cartridges -> carts/
    Carts = @{
        From = 'sound-player/carts'
        Names = @('tetris')
    }

    # --- Operator docs (shipped as-is) -> docs/
    #     Design/build docs (PLAN.md, ADDING_A_CARD.md, SNAPSHOT.md) are excluded.
    Docs = @{
        From = '.'
        Names = @(
            'GUIDE.md', 'MONITOR.md', 'BENCHMARKS.md',
            'SOUND_CARD.md', 'D7A_CARD.md', 'APU_CARD.md',
            'TEK_DISPLAY.md', 'MODEM_CARD.md', 'ALTAIR_FDC.md', 'SDI_CARD.md'
        )
    }

    # --- LICENSES/ (static text under packaging/licenses/) -> LICENSES/
    LicensesFrom = 'packaging/licenses'
}
