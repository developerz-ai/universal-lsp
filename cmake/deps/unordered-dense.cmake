# ankerl::unordered_dense — flat hash maps for the engine and analysis. MIT.
# Header-only.
add_library(vendor_unordered_dense INTERFACE)
add_library(vendor::unordered_dense ALIAS vendor_unordered_dense)

target_include_directories(vendor_unordered_dense SYSTEM INTERFACE
    "${ULSP_THIRD_PARTY}/unordered-dense/include")
