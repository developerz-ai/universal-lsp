# Faster rebuilds and links from tools the box already has. Both are PROBED and
# used when found, never required: a box without them builds the same targets,
# slower. `bin/dev doctor` reports which ones this box has.

# ccache, as the compiler launcher. A launcher the caller already chose (a cache
# variable, or the CMAKE_<LANG>_COMPILER_LAUNCHER environment variable) wins.
find_program(ULSP_CCACHE ccache)
if(ULSP_CCACHE)
    foreach(lang C CXX)
        if(NOT CMAKE_${lang}_COMPILER_LAUNCHER)
            set(CMAKE_${lang}_COMPILER_LAUNCHER "${ULSP_CCACHE}")
        endif()
    endforeach()
    message(STATUS "Compiler launcher: ${CMAKE_CXX_COMPILER_LAUNCHER}")
endif()

# mold, else lld, else the toolchain's default linker. Finding the program is not
# enough — the compiler driver has to accept `-fuse-ld=<name>` (gcc < 12.1 rejects
# mold) — so the flag is link-checked before it is used. CMAKE_LINKER_TYPE would
# say this in one line, but it needs CMake 3.29 and the floor here is 3.24.
include(CheckLinkerFlag)
foreach(linker mold lld)
    find_program(ULSP_LINKER_${linker} NAMES ${linker} ld.${linker})
    if(ULSP_LINKER_${linker})
        check_linker_flag(CXX "-fuse-ld=${linker}" ULSP_HAS_FUSE_LD_${linker})
        if(ULSP_HAS_FUSE_LD_${linker})
            add_link_options("-fuse-ld=${linker}")
            message(STATUS "Linker: ${linker}")
            break()
        endif()
    endif()
endforeach()
