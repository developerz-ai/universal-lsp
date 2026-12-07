# xxHash — content and section hashes. BSD-2-Clause. Header-only: XXH_INLINE_ALL
# makes every function static inline in the including TU, so there is no symbol to
# collide with graph-lite's own private copy (a later slice vendors that one).
add_library(vendor_xxhash INTERFACE)
add_library(vendor::xxhash ALIAS vendor_xxhash)

target_include_directories(vendor_xxhash SYSTEM INTERFACE "${ULSP_THIRD_PARTY}/xxhash")
target_compile_definitions(vendor_xxhash INTERFACE XXH_INLINE_ALL)
