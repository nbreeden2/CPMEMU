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
add_compile_options(-Wall -Wno-format-truncation)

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
    cromemco_d7a_card.c cromemco_sdi.c cromemco_wdi_card.c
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
    cromemco_d7a_card.c cromemco_sdi.c cromemco_wdi_card.c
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

# ---- tests ------------------------------------------------------------------
enable_testing()
find_package(Python3 COMPONENTS Interpreter)

add_test(NAME zexall
    COMMAND ${CMAKE_COMMAND} -E env sh ${CPMEMU_DIR}/tests/cpu/run-zex.sh)
set_tests_properties(zexall PROPERTIES TIMEOUT 1800)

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
    add_test(NAME companions_check
        COMMAND ${Python3_EXECUTABLE} tests/config/companions_check.py
        WORKING_DIRECTORY ${CPMEMU_DIR})
endif()
