# analysis — the translation layer. Turns tree-sitter output and plugin Tier 2/3
# rules into calls against graph-lite's generic node/edge API: "symbol" becomes a
# node type, "calls" becomes an edge type.
#
# This is the ONLY place where LSP vocabulary and graph vocabulary are allowed to
# meet. Every concept name that graph-lite is forbidden to know lives here.
#
# Links the tree-sitter runtime and every vendored grammar (cmake/Grammars.cmake).
# graph-lite never links this — the dependency runs one way.
add_library(ulsp_analysis STATIC
    src/grammars/registry.cpp)
add_library(ulsp::analysis ALIAS ulsp_analysis)

target_include_directories(ulsp_analysis PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_link_libraries(ulsp_analysis
    PUBLIC  graph-lite::graph-lite ulsp::engine vendor::tree_sitter
    PRIVATE ulsp_warnings ulsp_sanitizers)

ulsp_add_grammar_registry(ulsp_analysis)
