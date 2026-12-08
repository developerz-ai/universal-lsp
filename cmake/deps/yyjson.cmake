# yyjson — JSON-RPC read and write. MIT.
set(_dir "${yyjson_SOURCE_DIR}/src")

add_library(vendor_yyjson STATIC "${_dir}/yyjson.c")
add_library(vendor::yyjson ALIAS vendor_yyjson)

target_include_directories(vendor_yyjson SYSTEM PUBLIC "${_dir}")
target_link_libraries(vendor_yyjson PRIVATE ulsp_sanitizers)
ulsp_third_party_target(vendor_yyjson)
