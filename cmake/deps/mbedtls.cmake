# mbedTLS 3.6 LTS — TLS for `ulsp self-update` only (ADR 0016). Apache-2.0.
# Linked into ulsp_update and nothing else: the serving library never links TLS.
#
# Upstream's default configuration (include/mbedtls/mbedtls_config.h), unchanged:
# a trimmed config is a second thing to keep consistent with check_config.h, and
# the linker drops what the one GET client does not call.
set(_dir "${ULSP_THIRD_PARTY}/mbedtls")
file(GLOB _mbedtls_sources CONFIGURE_DEPENDS "${_dir}/library/*.c")

add_library(vendor_mbedtls STATIC ${_mbedtls_sources})
add_library(vendor::mbedtls ALIAS vendor_mbedtls)

target_include_directories(vendor_mbedtls SYSTEM PUBLIC "${_dir}/include")
target_include_directories(vendor_mbedtls PRIVATE "${_dir}/library")
if(WIN32)
    # Entropy comes from BCryptGenRandom.
    target_link_libraries(vendor_mbedtls PUBLIC bcrypt)
endif()
target_link_libraries(vendor_mbedtls PRIVATE ulsp_sanitizers)
ulsp_vendored_target(vendor_mbedtls)
