# Cache blocks use the static library only. Keep assembly and the CLI out of it.
set(_dir "${zstd_SOURCE_DIR}/lib")
file(GLOB _zstd_sources "${_dir}/common/*.c" "${_dir}/compress/*.c" "${_dir}/decompress/*.c")
add_library(vendor_zstd STATIC ${_zstd_sources})
add_library(vendor::zstd ALIAS vendor_zstd)
target_include_directories(vendor_zstd SYSTEM PUBLIC "${_dir}")
target_compile_definitions(vendor_zstd PRIVATE ZSTD_DISABLE_ASM ZSTD_LEGACY_SUPPORT=0)
target_link_libraries(vendor_zstd PRIVATE ulsp_sanitizers)
ulsp_third_party_target(vendor_zstd)
