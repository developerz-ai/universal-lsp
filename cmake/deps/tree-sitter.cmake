# tree-sitter runtime — the incremental parser every grammar plugs into. MIT.
# Upstream's amalgamation: lib.c includes every other runtime source. Instrumented
# under the sanitizer presets: it is hand-written C walking untrusted text.
set(_dir "${ULSP_THIRD_PARTY}/tree-sitter/lib")

add_library(vendor_tree_sitter STATIC "${_dir}/src/lib.c")
add_library(vendor::tree_sitter ALIAS vendor_tree_sitter)

target_include_directories(vendor_tree_sitter
    PRIVATE "${_dir}/src"
    SYSTEM PUBLIC "${_dir}/include")
# Same feature macros upstream's own CMakeLists sets; the WASM store stays off.
target_compile_definitions(vendor_tree_sitter PRIVATE _POSIX_C_SOURCE=200112L _DEFAULT_SOURCE)
target_link_libraries(vendor_tree_sitter PRIVATE ulsp_sanitizers)
ulsp_vendored_target(vendor_tree_sitter)
