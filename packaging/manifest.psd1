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
        @{ Src = 'sdi-display/build/sdi-display.exe';             Dst = 'sdi-display.exe' }
        # IMSAI VIO screen (VIO_CARD.md)
        @{ Src = 'vio-display/build/vio-display.exe';             Dst = 'vio-display.exe' }
        @{ Src = 'vdm-display/build/vdm-display.exe';             Dst = 'vdm-display.exe' }
        @{ Src = 'd7a-player/build/d7a-player.exe';               Dst = 'd7a-player.exe' }
        # graphical IMSAI / Altair / Cromemco Z-1 front panel (FRONT_PANEL.md);
        # loads panels\<model>\ from beside itself (see Dirs below)
        @{ Src = 'frontpanel-display/build/frontpanel-display.exe'; Dst = 'frontpanel-display.exe' }
        # disk activity window (DISK_DISPLAY.md): platter, 7-segment registers,
        # drive list; profiles turn it on with DISKVIEW = on
        @{ Src = 'disk-display/build/disk-display.exe';           Dst = 'disk-display.exe' }
        # profile editor: loopback web UI, embedded; runs the cpmemu.exe beside it
        @{ Src = 'profile-editor/build/profile-editor.exe';       Dst = 'profile-editor.exe' }
        # pictures to and from Cromemco SDI .PXS files (PXS_TOOLS.md); a
        # command-line program, plain C, no DLLs
        @{ Src = 'pxsconv/build/pxsconv.exe';                     Dst = 'pxsconv.exe' }
        # frozen Python audio player (self-contained; bundles Python + mido +
        # sidplayfp.exe). ~32 MB.
        @{ Src = 'sound-player/dist/sound-player.exe';            Dst = 'sound-player.exe' }

        # shared runtime DLLs (one copy; SDL3 = zlib license, in LICENSES/)
        @{ Src = 'dazzler-display/SDL3-3.4.4/lib/x64/SDL3.dll';   Dst = 'SDL3.dll' }

        # config + launch assets
        @{ Src = 'cpmemu/CPMEMU.CNF';                             Dst = 'CPMEMU.CNF' }
        @{ Src = 'cpmemu/build/modem-phonebook.txt';             Dst = 'modem-phonebook.txt' }
        @{ Src = 'd7a-player/build/d7a-player.cnf';               Dst = 'd7a-player.cnf' }
    )

    # --- Whole folders copied recursively: Src (repo-relative) -> Dst.
    #     frontpanel-display's artwork, layouts and sounds (z80pack; their
    #     notices are in panels\CREDITS.txt and LICENSES\frontpanel.txt).
    Dirs = @(
        @{ Src = 'frontpanel-display/panels';                     Dst = 'panels' }
    )

    # --- VC++ runtime DLLs: bundled next to the exes so there is NOTHING to
    #     install. Sourced from the host's System32 at package time (correct
    #     arch, always present on a dev box). Redistributable per the MS VC++
    #     redist terms.
    VcRuntime = @('vcruntime140.dll', 'msvcp140.dll')

    # --- ROMs (all; small) -> rom/
    Roms = @{
        From = 'rom'
        Names = @(
            # IMSAI / Altair
            'memon80.hex', 'basic4k.hex', 'basic8k.hex', 'basic8k-Edited.hex',
            'xybasic.hex', 'mpu-a-rom.hex', 'viofm1.hex',
            # CUTER for the VDM machine (with CUTS) and its source
            'cuter-vdm.hex', 'cuter-vdm.asm',
            'FDCBOOT-FF00.hex', 'FDCBOOT-F800.HEX',
            # Cromemco: RDOS boot ROMs (16FDC), MBC, Z-1 chassis monitors
            'rdos252.hex', 'rdos0308.hex', 'rdos0312.hex', 'rdos1.hex',
            'mbc.hex', 'z1mon-1.0.hex', 'z1mon-1.4.hex',
            # Z-1 combined boot image: RDOS (C000) + z1mon (E000)
            'z1-boot.hex',
            # Cromemco SDI colour-graphics demo (16 colour bars)
            'sdibars.hex'
        )
    }

    # --- Profiles (template set) -> profiles/
    #     Staging adds "FIF_DISKMAP = ..\disks\diskmap.json" to any profile that
    #     neither sets FIF_DISKMAP nor INCLUDEs the base CNF, so every profile
    #     can find the disks under the default internal FIF backend.
    #     The shipped set (Neil's 1.4 curation, 2026-12-04). The other profiles
    #     in cpmemu/profiles (quiet, tek4010, mandel, comms, midi, midi2, panel,
    #     sdi-demo and the sdi*/dazbench test rigs) stay in source for
    #     developers and tests but are not shipped.
    Profiles = @{
        From = 'cpmemu/profiles'
        Names = @(
            'default.cnf', 'GameNight.cnf', 'dazzler.cnf',
            'altair.cnf', 'altair63k.cnf', 'altair8mb.cnf',
            'DCDD.disks.cnf', 'DCDD.disks-63k.cnf', 'DCDD.disks-8mb.cnf',
            'cromemco.cnf', 'cdos.cnf', 'cdos-sdi.cnf', 'cromix.cnf', 'cromemco-sdi.cnf', 'z1.cnf',
            'imsai-sdi.cnf', 'imsai-vio.cnf', 'Christmas.cnf',
            'altair-vdm.cnf', 'altair-vdm14.cnf', 'TARBELL.disks.cnf', 'TARBELL14.disks.cnf',
            'CFDC.disks.cnf', 'CFDC.disks-cdos.cnf', 'CFDC.disks-cdos-sdi.cnf', 'CFDC.disks-cromix.cnf',
            'CFDC.disks-sdi.cnf'
        )
    }

    # --- Disk corpus -> disks/
    #     CURATE HERE (the folder, not this manifest). Disks.From is copied
    #     WHOLESALE into the package's disks\ folder, preserving its subfolders:
    #       dist\Disks\FIF\   -> disks\FIF\   (.unpacked/.dsk/.hdd + diskmap.json,
    #                                          IMSAI/Cromemco format; used as-is)
    #       dist\Disks\DCDD\  -> disks\DCDD\  (Altair 88-DCDD .dsk - a DIFFERENT
    #                                          on-disk format; do not cross them)
    #       dist\Disks\TARBELL\ -> disks\TARBELL\ (Tarbell 1011D 8-inch .dsk,
    #                                          z80pack's VDM disks as they come)
    #     CPMEMU.CNF's FIF_DISKMAP points at disks\FIF\diskmap.json; the DCDD
    #     profiles' PATH= points at disks\DCDD\. NOTE: dist\ is the packager's
    #     output area (gitignored), so the corpus is a local, un-versioned set.
    Disks = @{
        From = 'dist/Disks'
    }

    # --- CUTS cassette tapes folder -> tapes/ (just its README; tapes are
    #     made there with MON> TAPE n NEW)
    Tapes = @{
        From = 'packaging/tapes'
        Names = @('README.txt')
    }

    # --- sound-player cartridges -> carts/
    Carts = @{
        From = 'sound-player/carts'
        Names = @('tetris', 'ChristmasMusic')
    }

    # --- Operator docs (shipped as-is) -> docs/
    #     Design/build docs (PLAN.md, ADDING_A_CARD.md, SNAPSHOT.md) are excluded.
    Docs = @{
        From = '.'
        Names = @(
            'GUIDE.md', 'MONITOR.md', 'BENCHMARKS.md',
            'SOUND_CARD.md', 'D7A_CARD.md', 'APU_CARD.md',
            'TEK_DISPLAY.md', 'MODEM_CARD.md', 'ALTAIR_FDC.md', 'SDI_CARD.md', 'VIO_CARD.md', 'VDM1_CARD.md',
            'FRONT_PANEL.md', 'DISK_DISPLAY.md', 'COMPANIONS.md'
        )
    }

    # --- CP/M program manuals (copied here from their own project repos) -> docs/
    #     User manuals for the bundled disk utilities. SDIR-SATTR.txt also
    #     documents SATTR (and SREN). Re-sync from the source projects when they
    #     change (they are copies, not live references).
    ProgramManuals = @{
        From = 'program-manuals'
        Names = @('SEDIT.md', 'SDIR-SATTR.txt', 'SCOPY.txt', 'HEDIT.md')
    }

    # --- Extra drop-in docs -> docs/ (OPTIONAL). Every file in this folder is
    #     copied into the package docs\ on each build. Like dist\Disks it lives
    #     under dist\ (the packager's output area, gitignored) - a local drop-in
    #     for PDFs / notes you want bundled without adding them to the repo.
    #     Skipped silently if the folder is absent or empty.
    ExtraDocsFrom = 'dist/Docs'

    # --- LICENSES/ (static text under packaging/licenses/) -> LICENSES/
    LicensesFrom = 'packaging/licenses'
}
