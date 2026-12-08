# tinf — gzip inflate for a release tarball (ADR 0016). Zlib license. Linked into
# ulsp_update only, and it only ever sees bytes whose sha256 is already verified.
set(_dir "${ULSP_THIRD_PARTY}/tinf/src")

add_library(vendor_tinf STATIC "${_dir}/tinflate.c" "${_dir}/tinfgzip.c" "${_dir}/crc32.c")
add_library(vendor::tinf ALIAS vendor_tinf)

target_include_directories(vendor_tinf SYSTEM PUBLIC "${_dir}")
target_link_libraries(vendor_tinf PRIVATE ulsp_sanitizers)
ulsp_vendored_target(vendor_tinf)
