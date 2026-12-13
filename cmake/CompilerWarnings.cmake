# One warning set, applied through a single INTERFACE target. A subsystem that
# wants different warnings is a subsystem that stops being checked — link
# `ulsp_warnings` everywhere instead.
add_library(ulsp_warnings INTERFACE)

# Applies to C and C++ alike. graph-lite's public header is C, and the test that
# proves it is a C translation unit — handing it C++-only flags produces a wall of
# "valid for C++ but not for C" noise that trains everyone to ignore the output.
target_compile_options(ulsp_warnings INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wcast-align
    -Wunused
    -Wconversion
    -Wsign-conversion
    -Wdouble-promotion
    -Wformat=2
    # Position encoding, arena offsets and CSR indices are all integer maths on
    # untrusted input. -Wconversion above is the one that catches the class of
    # bug that panics a language server on an astral-plane codepoint.
    -Wnull-dereference)

# C++ only.
target_compile_options(ulsp_warnings INTERFACE
    $<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor>
    $<$<COMPILE_LANGUAGE:CXX>:-Woverloaded-virtual>
    $<$<COMPILE_LANGUAGE:CXX>:-Wold-style-cast>)

# The MSVC C runtime marks ISO C's getenv and fopen "deprecated" in favour of
# its own _dupenv_s / fopen_s, which exist nowhere else. That is a vendor
# preference, not a defect in portable code: this opts out of that one family
# and nothing more (every other -Wdeprecated-declarations still fails the build).
target_compile_definitions(ulsp_warnings INTERFACE $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS>)

if(ULSP_WERROR)
    target_compile_options(ulsp_warnings INTERFACE -Werror)
endif()

# -Wl,--as-needed is harmless everywhere, but -Wl,-z,pack-relative-relocs emits
# SHT_RELR: kernels before 5.43 reject those relocations with "unrecognized
# relocation (0x2a); final link failed: Bad value" when gtest_discover_tests runs
# the freshly linked test binaries. A link-only probe cannot see that, because ld
# happily emits a relocation the kernel will refuse to load. Build and run the
# probe with the same flag; fail closed if the compiler, linker, loader or kernel
# disagrees.
# No warning, flag or guard above changes either way.
add_link_options(-Wl,--as-needed)

if(CMAKE_CROSSCOMPILING)
    # A cross-built probe cannot be executed on the host; keep portable relocs.
    return()
endif()

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ulsp_relr_probe.cpp"
    "int main() { return 0; }\n")
# try_run executes the probe; a link-only probe would accept SHT_RELR on a
# kernel that rejects it.
try_run(_ulsp_relr_probe_exit _ulsp_relr_probe_linked
    "${CMAKE_CURRENT_BINARY_DIR}/ulsp_relr_probe"
    SOURCES "${CMAKE_CURRENT_BINARY_DIR}/ulsp_relr_probe.cpp"
    LINK_OPTIONS -Wl,-z,pack-relative-relocs
    COMPILE_OUTPUT_VARIABLE _ulsp_relr_probe_build_log)

set(_ulsp_relr_supported FALSE)
if(_ulsp_relr_probe_linked AND _ulsp_relr_probe_exit EQUAL 0)
    set(_ulsp_relr_supported TRUE)
endif()

if(_ulsp_relr_supported)
    add_link_options(-Wl,-z,pack-relative-relocs)
    message(STATUS "Linker relocations: SHT_RELR probe passed")
else()
    message(STATUS "Linker relocations: SHT_RELR unsupported; portable relocations")
    message(STATUS "SHT_RELR probe build: ${_ulsp_relr_probe_build_log}")
endif()
