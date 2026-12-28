# CMakeLists.txt - the Linux build (LINUX_PORT.md section 7).
#
# Windows keeps its build.bat files; this builds the same programs on
# Linux. tests/build/sources_check.py (run by ctest) checks that each
# target's source list matches its build.bat, so the two can't drift.
#
#   cmake -S . -B build-linux -G Ninja
#   cmake --build build-linux
#   ctest --test-dir build-linux --output-on-failure
#
# Programs land where the Windows build puts them (cpmemu/build/,
# cpmemu/build-tk/), beside their profiles, ROMs and disks.

cmake_minimum_required(VERSION 3.21)
project(cpmemu C)

if(WIN32)
    message(FATAL_ERROR "On Windows, use cpmemu\\build.bat (LINUX_PORT.md decision D4).")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)          # gnu11: POSIX + GNU names (strcasecmp, ...)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
# Match build.bat (/O2, no NDEBUG): asserts stay on, and the vendored Am9511
# code's NDEBUG-only am_dump() macro doesn't compile anyway.
set(CMAKE_C_FLAGS_RELEASE "-O2")
# -Wall, less one family: GCC's "snprintf output may be truncated" notes flag
# bounded copies where cutting a long name short is the intended, safe result.
# Set per target (CPMEMU_WARN), so SDL3 built from source keeps its own.
set(CPMEMU_WARN -Wall -Wno-format-truncation)

set(CPMEMU_DIR ${CMAKE_SOURCE_DIR}/cpmemu)
set(SRC ${CPMEMU_DIR}/src)
set(FIFC ${CMAKE_SOURCE_DIR}/fifc)

# ---- cpmemu and cpmemutk --------------------------------------------------
# The same lists as cpmemu\build.bat and cpmemu\build-tk.bat, in the same
# order, with each *_win.c swapped for its *_posix.c.

set(CPMEMU_SOURCES
    main.c cpu.c memory.c io.c tty_posix.c hex.c fif.c trace.c monitor.c
    docs_open_posix.c speed_meter.c config.c bp.c bpio.c disasm.c s100.c
    card_desc.c tooling.c companions.c autostart_posix.c bglog.c dazzler.c
    panel.c diskview.c machine.c control.c serial_cmd.c serial_tcp.c
    serial_com_posix.c serial_file.c serial_modem.c serial_midi_posix.c
    midi_parse.c sio2.c sio88.c ptr300.c sound.c sound_midi.c rtc.c dcdd.c
    disk_activity.c disk_timing.c am9511_card.c snapshot.c
    am9511/am9511.c am9511/floatcnv.c am9511/ova.c
    cromemco_tuart_card.c cromemco_tuart/cromemco-tu-art.c
    cromemco_tuart/cromemco-hal.c cromemco_fdc_card.c
    cromemco_fdc/cromemco-fdc.c cromemco_fdc/cromemco-fdc-stubs.c
    cromemco_d7a_card.c cromemco_sdi.c imsai_vio.c proctec_vdm.c tarbell.c proctec_cuts.c cromemco_wdi_card.c
    cromemco_wdi/cromemco-wdi.c
)

set(CPMEMUTK_SOURCES
    main_tk.c cpu.c memory.c io.c tty_posix.c hex.c fif.c trace.c monitor.c
    docs_open_posix.c speed_meter.c config.c bp.c bpio.c disasm.c s100.c
    card_desc.c bglog.c dazzler.c panel.c machine.c control.c serial_cmd.c
    serial_tcp.c serial_com_posix.c serial_file.c serial_modem.c sio2.c
    sio88.c ptr300.c sound.c sound_midi.c serial_midi_posix.c midi_parse.c
    rtc.c dcdd.c disk_activity.c disk_timing.c am9511_card.c snapshot.c
    am9511/am9511.c am9511/floatcnv.c am9511/ova.c
    cromemco_tuart_card.c cromemco_tuart/cromemco-tu-art.c
    cromemco_tuart/cromemco-hal.c cromemco_fdc_card.c
    cromemco_fdc/cromemco-fdc.c cromemco_fdc/cromemco-fdc-stubs.c
    cromemco_d7a_card.c cromemco_sdi.c imsai_vio.c proctec_vdm.c tarbell.c proctec_cuts.c cromemco_wdi_card.c
    cromemco_wdi/cromemco-wdi.c
)

set(FIFC_SOURCES
    fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c
    fif_diskmap.c fif_local_glue.c
)

list(TRANSFORM CPMEMU_SOURCES   PREPEND ${SRC}/)
list(TRANSFORM CPMEMUTK_SOURCES PREPEND ${SRC}/)
list(TRANSFORM FIFC_SOURCES     PREPEND ${FIFC}/)

function(cpmemu_target name outdir)
    target_compile_definitions(${name} PRIVATE FIF_LOCAL)
    target_include_directories(${name} PRIVATE
        ${SRC}/cromemco_fdc ${SRC}/cromemco_tuart ${SRC}/cromemco_wdi
        ${FIFC} ${CMAKE_SOURCE_DIR}/common)
    target_compile_options(${name} PRIVATE ${CPMEMU_WARN})
    target_link_libraries(${name} PRIVATE m)
    set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${outdir})
endfunction()

# cpu.c builds its core twice from cpu_core.inc (with and without the
# front-panel hooks); each copy leaves some register helpers unused.
set_source_files_properties(${SRC}/cpu.c PROPERTIES COMPILE_OPTIONS -Wno-unused-function)
# Vendored z80pack code, kept as upstream wrote it.
set_source_files_properties(${SRC}/cromemco_wdi/cromemco-wdi.c PROPERTIES
    COMPILE_OPTIONS -Wno-unused-but-set-variable)

add_executable(cpmemu ${CPMEMU_SOURCES} ${FIFC_SOURCES})
cpmemu_target(cpmemu ${CPMEMU_DIR}/build)

add_executable(cpmemutk ${CPMEMUTK_SOURCES} ${FIFC_SOURCES})
cpmemu_target(cpmemutk ${CPMEMU_DIR}/build-tk)

# Seed cpmemu/build/ the way build.bat does: copy each runtime file only if
# it isn't there yet, so a user's edited copy is never overwritten.
# Runs on every build (not only when cpmemu relinks), so a file added to the
# repo later still reaches build/. It copies only what is missing.
add_custom_target(seed ALL
    COMMAND ${CMAKE_COMMAND}
        -DCPMEMU_DIR=${CPMEMU_DIR} -DREPO=${CMAKE_SOURCE_DIR}
        -P ${CMAKE_SOURCE_DIR}/packaging/seed-build.cmake
    VERBATIM)
add_dependencies(seed cpmemu cpmemutk)

# ---- display programs (SDL3) --------------------------------------------------
# Each lands in <name>/build/, as on Windows, where cpmemu's autostart looks
# for it in the dev tree. SDL3: the system's if CMake finds one, else 3.4.4
# (the version the Windows build uses) built from source. Ubuntu 24.04 has
# no SDL3 package (LINUX_PORT.md section 7).

option(CPMEMU_DISPLAYS "Build the SDL3 display programs" ON)
if(CPMEMU_DISPLAYS)
    find_package(SDL3 CONFIG QUIET)
    if(NOT SDL3_FOUND)
        include(FetchContent)
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
        set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
        set(SDL_TESTS OFF CACHE BOOL "" FORCE)
        set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(SDL3
            URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.4/SDL3-3.4.4.tar.gz
            DOWNLOAD_EXTRACT_TIMESTAMP ON)
        FetchContent_MakeAvailable(SDL3)
    endif()
    find_package(OpenGL REQUIRED)

    set(COMMON ${CMAKE_SOURCE_DIR}/common)
    function(display_target name)
        set(dir ${CMAKE_SOURCE_DIR}/${name})
        list(TRANSFORM ARGN PREPEND ${dir}/)
        add_executable(${name} ${ARGN})
        target_include_directories(${name} PRIVATE ${COMMON})
        target_compile_options(${name} PRIVATE ${CPMEMU_WARN})
        target_link_libraries(${name} PRIVATE SDL3::SDL3 m)
        # Finds libSDL3.so.0 beside itself (the package) or, in the dev
        # tree, in SDL3's build folder by a relative path.
        set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${dir}/build
            BUILD_RPATH_USE_ORIGIN ON BUILD_RPATH "\$ORIGIN")
    endfunction()

    # The same lists as each program's build.bat.
    display_target(tek-display src/main.c src/tube.c src/tek4010.c src/font_8x16.c)
    display_target(dazzler-display src/main.c)
    display_target(sdi-display src/main.c)
    display_target(vio-display src/main.c)
    display_target(vdm-display src/main.c)
    display_target(disk-display src/main.c)
    display_target(d7a-player src/main.c)
    display_target(frontpanel-display src/main.c src/fp_compat.c
        src/fp/lpanel.c src/fp/lp_font.c src/fp/lp_gfx.c src/fp/lp_main.c
        src/fp/lp_materials.c src/fp/lp_switch.c src/fp/lp_utils.c
        src/fp/lp_window.c)

    # Vendored rricharz/Tek4010 decoder, kept as upstream wrote it.
    set_source_files_properties(${CMAKE_SOURCE_DIR}/tek-display/src/tek4010.c
        PROPERTIES COMPILE_OPTIONS -Wno-unused-variable)

    set(FP ${CMAKE_SOURCE_DIR}/frontpanel-display)
    target_compile_definitions(frontpanel-display PRIVATE WANT_SDL)
    target_include_directories(frontpanel-display PRIVATE ${FP}/src/compat ${FP}/src/fp)
    target_link_libraries(frontpanel-display PRIVATE OpenGL::GL)
    add_custom_command(TARGET frontpanel-display POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${FP}/panels ${FP}/build/panels
        VERBATIM)
endif()

# ---- profile-editor (no SDL: a loopback web server + the browser) ---------
set(PE ${CMAKE_SOURCE_DIR}/profile-editor)
add_executable(pe-embed ${PE}/tools/embed.c)
target_compile_options(pe-embed PRIVATE ${CPMEMU_WARN})
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ui_files.c
    COMMAND pe-embed ${CMAKE_CURRENT_BINARY_DIR}/ui_files.c
            ${PE}/ui/index.html ${PE}/ui/app.css ${PE}/ui/app.js
    DEPENDS pe-embed ${PE}/ui/index.html ${PE}/ui/app.css ${PE}/ui/app.js
    VERBATIM)
# The same list as profile-editor/build.bat (ui_files.c is generated).
set(PROFILE_EDITOR_SOURCES src/main.c src/http.c src/api.c src/cnf.c src/json.c
    ../cpmemu/src/docs_open_posix.c)
list(TRANSFORM PROFILE_EDITOR_SOURCES PREPEND ${PE}/)
add_executable(profile-editor ${PROFILE_EDITOR_SOURCES}
    ${CMAKE_CURRENT_BINARY_DIR}/ui_files.c)
target_include_directories(profile-editor PRIVATE ${PE}/src ${CMAKE_SOURCE_DIR}/common)
target_compile_options(profile-editor PRIVATE ${CPMEMU_WARN})
set_target_properties(profile-editor PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PE}/build)

# ---- pxsconv (pictures to and from Cromemco SDI .PXS; PXS_TOOLS.md) -----------
# The same list as pxsconv/build.bat. stb.c is Sean Barrett's stb_image /
# stb_image_write (public domain), built as upstream wrote it.
set(PXSCONV_SOURCES src/main.c src/pxs.c src/image.c src/stb.c)
list(TRANSFORM PXSCONV_SOURCES PREPEND ${CMAKE_SOURCE_DIR}/pxsconv/)
add_executable(pxsconv ${PXSCONV_SOURCES})
target_compile_options(pxsconv PRIVATE ${CPMEMU_WARN})
set_source_files_properties(${CMAKE_SOURCE_DIR}/pxsconv/src/stb.c PROPERTIES COMPILE_OPTIONS -w)
target_link_libraries(pxsconv PRIVATE m)
set_target_properties(pxsconv PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/pxsconv/build)

# ---- tests ------------------------------------------------------------------
enable_testing()
find_package(Python3 COMPONENTS Interpreter)

add_test(NAME zexall
    COMMAND ${CMAKE_COMMAND} -E env sh ${CPMEMU_DIR}/tests/cpu/run-zex.sh)
set_tests_properties(zexall PROPERTIES TIMEOUT 1800)

# profile-editor's line model: every shipped profile loads and saves back
# byte-identical.
add_test(NAME profile_roundtrip
    COMMAND profile-editor --roundtrip ${CPMEMU_DIR}/profiles)

if(Python3_FOUND)
    add_test(NAME sources_check
        COMMAND ${Python3_EXECUTABLE} ${CPMEMU_DIR}/tests/build/sources_check.py
                ${CMAKE_SOURCE_DIR}/CMakeLists.txt)
    add_test(NAME config_keys
        COMMAND ${Python3_EXECUTABLE} tests/config/keys.py
        WORKING_DIRECTORY ${CPMEMU_DIR})
    add_test(NAME default_cnf
        COMMAND ${Python3_EXECUTABLE} tests/config/default_cnf.py
        WORKING_DIRECTORY ${CPMEMU_DIR})
    add_test(NAME gen_cnf_ref
        COMMAND ${Python3_EXECUTABLE} ../packaging/gen-cnf-ref.py --check
        WORKING_DIRECTORY ${CPMEMU_DIR})
    # pxsconv writes the same files as the reference code (tests/sdi/pxs.py)
    # and every option does what it says.
    add_test(NAME pxsconv_check
        COMMAND ${Python3_EXECUTABLE} tests/sdi/pxsconv_check.py
                $<TARGET_FILE:pxsconv>
        WORKING_DIRECTORY ${CPMEMU_DIR})
    # The sound card's PLAY ALL (OUT B0h,4n): sound-player's logic with
    # stand-in renderers, and cpmemu's card against a stand-in player
    # (port 13953). Silent.
    add_test(NAME sound_playall
        COMMAND ${Python3_EXECUTABLE} tests/sound/playall_check.py
                $<TARGET_FILE:cpmemu>
        WORKING_DIRECTORY ${CPMEMU_DIR})
    add_test(NAME companions_check
        COMMAND ${Python3_EXECUTABLE} tests/config/companions_check.py
        WORKING_DIRECTORY ${CPMEMU_DIR})
    # Every profile-editor endpoint, against a throw-away copy of the
    # profiles (port 13791).
    add_test(NAME profile_editor_api
        COMMAND ${Python3_EXECUTABLE} ${PE}/tests/api_check.py)
    set_tests_properties(profile_editor_api PROPERTIES TIMEOUT 300 RUN_SERIAL ON)
    # Display programs start, link and close with cpmemu (needs Xvfb, which
    # keeps every window off the desktop).
    find_program(XVFB Xvfb)
    find_program(XWININFO xwininfo)
    if(CPMEMU_DISPLAYS AND XVFB AND XWININFO)
        add_test(NAME autostart
            COMMAND ${Python3_EXECUTABLE} tests/companions/autostart_check.py
            WORKING_DIRECTORY ${CPMEMU_DIR})
        set_tests_properties(autostart PROPERTIES TIMEOUT 180 RUN_SERIAL ON)
    endif()
endif()
