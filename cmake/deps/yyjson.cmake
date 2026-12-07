# yyjson — JSON-RPC read and write. MIT.
set(_dir "${ULSP_THIRD_PARTY}/yyjson/src")

add_library(vendor_yyjson STATIC "${_dir}/yyjson.c")
add_library(vendor::yyjson ALIAS vendor_yyjson)

target_include_directories(vendor_yyjson SYSTEM PUBLIC "${_dir}")
target_link_libraries(vendor_yyjson PRIVATE ulsp_sanitizers)
ulsp_vendored_target(vendor_yyjson)
