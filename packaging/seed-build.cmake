# seed-build.cmake - fill cpmemu/build/ and cpmemu/build-tk/ with their
# runtime files, as cpmemu\build.bat and build-tk.bat do on Windows. Run by
# the Linux CMake build after linking (cmake -P). Each file is copied only
# when it isn't there yet, so an edited copy is never overwritten.
#
#   cmake -DCPMEMU_DIR=<repo>/cpmemu -DREPO=<repo> -P seed-build.cmake

set(B ${CPMEMU_DIR}/build)
set(T ${CPMEMU_DIR}/build-tk)

function(seed_file from to)
    if(EXISTS "${from}" AND NOT EXISTS "${to}")
        get_filename_component(dir "${to}" DIRECTORY)
        file(MAKE_DIRECTORY "${dir}")
        file(COPY_FILE "${from}" "${to}")
    endif()
endfunction()

function(seed_dir from to)
    if(IS_DIRECTORY "${from}" AND NOT EXISTS "${to}")
        get_filename_component(parent "${to}" DIRECTORY)
        file(MAKE_DIRECTORY "${parent}")
        file(COPY "${from}/" DESTINATION "${to}")
        message(STATUS "Seeded ${to}")
    endif()
endfunction()

# cpmemu/build/
seed_file(${CPMEMU_DIR}/CPMEMU.CNF          ${B}/CPMEMU.CNF)
seed_file(${CPMEMU_DIR}/modem-phonebook.txt ${B}/modem-phonebook.txt)
file(GLOB profiles ${CPMEMU_DIR}/profiles/*.cnf)
foreach(f ${profiles})
    get_filename_component(n ${f} NAME)
    seed_file(${f} ${B}/profiles/${n})
endforeach()
# Both spellings: globs are case-sensitive on Linux (FDCBOOT-F800.HEX).
file(GLOB roms ${REPO}/rom/*.hex ${REPO}/rom/*.HEX)
foreach(f ${roms})
    get_filename_component(n ${f} NAME)
    seed_file(${f} ${B}/rom/${n})
endforeach()
foreach(d FIF CFDC DCDD TARBELL)
    seed_dir(${REPO}/dist/Disks/${d} ${B}/disks/${d})
endforeach()
# The CUTS tapes folder (MON> TAPE n NEW makes tapes there).
seed_file(${REPO}/packaging/tapes/README.txt ${B}/tapes/README.txt)
file(GLOB carts LIST_DIRECTORIES true ${REPO}/sound-player/carts/*)
foreach(c ${carts})
    if(IS_DIRECTORY ${c})
        get_filename_component(n ${c} NAME)
        seed_dir(${c} ${B}/carts/${n})
    endif()
endforeach()

# cpmemu/build-tk/
seed_file(${CPMEMU_DIR}/tk.cnf     ${T}/CPMEMU.CNF)
seed_file(${CPMEMU_DIR}/sample.tks ${T}/sample.tks)
