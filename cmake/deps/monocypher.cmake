# Monocypher — Ed25519 + BLAKE2b, to verify the minisign signature on a release's
# SHA256SUMS (ADR 0016). BSD-2-Clause / CC0-1.0. Linked into ulsp_update only.
set(_dir "${ULSP_THIRD_PARTY}/monocypher/src")

add_library(vendor_monocypher STATIC
    "${_dir}/monocypher.c"
    "${_dir}/optional/monocypher-ed25519.c")
add_library(vendor::monocypher ALIAS vendor_monocypher)

target_include_directories(vendor_monocypher SYSTEM PUBLIC "${_dir}" "${_dir}/optional")
target_link_libraries(vendor_monocypher PRIVATE ulsp_sanitizers)
ulsp_vendored_target(vendor_monocypher)
