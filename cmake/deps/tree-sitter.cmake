# tree-sitter runtime — the incremental parser every grammar plugs into. MIT.
# Upstream's amalgamation: lib.c includes every other runtime source. Instrumented
# under the sanitizer presets: it is hand-written C walking untrusted text.
# Its query.c is a patched copy: compiling a query, not parsing, dominated a first parse. So are
# subtree.c and parser.c: they read a count that another thread changes. And parser.c and stack.c:
# on some texts error recovery had no end, or took a thread's stack.
set(_dir "${tree-sitter_SOURCE_DIR}/lib")
set(TREE_SITTER_SRC "${_dir}/src")
set(TREE_SITTER_PATCHED "${CMAKE_BINARY_DIR}/generated/tree_sitter")
include("${CMAKE_CURRENT_LIST_DIR}/../patches/tree-sitter-query.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../patches/tree-sitter-ref-count.cmake")
# The copy is made, and the original's hash checked, at configure time only.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${TREE_SITTER_SRC}/query.c" "${TREE_SITTER_SRC}/lib.c"
    "${TREE_SITTER_SRC}/subtree.c" "${TREE_SITTER_SRC}/parser.c" "${TREE_SITTER_SRC}/stack.c")

add_library(vendor_tree_sitter "${TREE_SITTER_PATCHED}/lib.c")
add_library(vendor::tree_sitter ALIAS vendor_tree_sitter)

target_include_directories(vendor_tree_sitter
    PRIVATE "${_dir}/src"
    SYSTEM PUBLIC "${_dir}/include")
# Same feature macros upstream's own CMakeLists sets; the WASM store stays off.
target_compile_definitions(vendor_tree_sitter PRIVATE _POSIX_C_SOURCE=200112L _DEFAULT_SOURCE)
target_link_libraries(vendor_tree_sitter PRIVATE ulsp_sanitizers)
ulsp_third_party_target(vendor_tree_sitter)
