# Tree-sitter grammars, one object library `ts_grammar_<id>` per language, built
# from the generated parser.c (+ hand-written scanner.c) inside each grammar row's
# fetched archive (cmake/ThirdParty.cmake). The language list is read from
# third_party/manifest.json — the manifest is the single source of truth; nothing
# here lists the supported languages. All of them link into one library, `ulsp_grammars`:
# 70 MB of tables that change only with a re-pin, apart from the analysis code that
# changes all day (cmake/LibraryType.cmake).
#
# parser.c is a giant table of parse states: compiled -O2 and UNINSTRUMENTED even
# under the asan preset (instrumenting table reads costs minutes and finds
# nothing). scanner.c is hand-written C where grammar bugs actually live, so it
# gets the project sanitizers.
#
# Both are built -fno-strict-aliasing (#95). Most upstreams still ship the old
# `tree_sitter/array.h`, whose macros cast `Array(T) *` to `Array *` and write
# `contents` through the cast. Under GCC -O2 type-based alias analysis then keeps
# a stale `contents` across the realloc in `array_push`: a use-after-realloc that
# corrupts the heap. The flag changes codegen semantics; it silences no warning.
# MSVC is excluded: it has no type-based alias analysis to turn off.
# Guard: scripts/lint/grammar-array-aliasing.ts.
#
# The generator writes a pragma into a parser.c whose lexer has over 300 states that turns the
# optimiser off for all of it, to spare the compiler: 20 of ours, which -O2 does not reach. Those
# in ULSP_OPTIMIZED_LEXERS are compiled through a file that includes them without it.
#
# Every scanner.c is compiled with a generated header force-included that
# prototypes `void *<symbol>_external_scanner_create(void)` (#121, #123). Most
# upstream scanners define it with an empty, unprototyped `()`, and tree-sitter
# calls it through `void *(*)(void)`. C17 6.7.6.3p15 makes the two compatible, but
# clang's -fsanitize=function (in UBSan's `undefined` for C since clang 17) hashes
# the K&R type differently and aborts the first parse ("call through pointer to
# incorrect function type"). With the prototype in scope first, the definition
# takes the prototyped composite type, so the callee's type hash matches the call
# and the scanner keeps the full sanitizer set — no check is switched off. A
# scanner whose `create` disagrees with the prototype is now a compile error.
# Regression: the clang `asan` preset runs analysis_grammar_registry_test, which
# parses through every scanner. Check: scripts/sanitizer-commands.ts (asan build).
#
# That header also tells a scanner that it has 8 bytes less for its state than it has. A scanner
# writes the state into a buffer inside the parser, and behind it stands the parser's pointer to
# its stack. YAML's, Python's and Ruby's look for room for one to three bytes less than they then
# write, so a deeply nested file wrote over that pointer (ASan does not see it: it is one object).
# A check that is late by so little now ends inside the buffer, in these three and in the next.
# Regression: analysis_scanner_state_test.

# Ids in manifest order; per id: ULSP_GRAMMAR_<id>_SYMBOL / _TAGS.
set(ULSP_GRAMMAR_IDS "")

add_library(ulsp_grammars)
set_target_properties(ulsp_grammars PROPERTIES LINKER_LANGUAGE C)
# For the link: the scanners inside are instrumented.
target_link_libraries(ulsp_grammars PRIVATE ulsp_sanitizers)

# A grammar is on this list for a share of the instructions of reading a project, measured in a
# build like the published one (clang, LTO), that is worth the seconds clang takes longer over it:
#   cpp 4.1% for 4 s, kotlin 2.5% for 8 s, ruby 2.4% for 1 s
# All 20 would take 142 s longer, Swift 34 and PowerShell 33 of them. What those would gain was not
# measured. How to: docs/engine/performance.md, "what reading a file costs".
set(ULSP_OPTIMIZED_LEXERS cpp kotlin ruby)

# The file to compile for the parser.c in `src_dir`: itself, or one that includes it with the
# optimiser on. MSVC reads the pragma whatever is undefined; every binary we ship is clang's.
function(_ulsp_optimized_parser out id src_dir)
    set(${out} "${src_dir}/parser.c" PARENT_SCOPE)
    if(CMAKE_C_COMPILER_ID STREQUAL "MSVC" OR NOT id IN_LIST ULSP_OPTIMIZED_LEXERS)
        return()
    endif()
    file(READ "${src_dir}/parser.c" _head LIMIT 2000) # tables follow, megabytes of them
    string(CONCAT _known "#ifdef _MSC_VER[\r\n]+#pragma optimize[^\r\n]+[\r\n]+"
        "#elif defined\\(__clang__\\)[\r\n]+#pragma clang optimize off[\r\n]+"
        "#elif defined\\(__GNUC__\\)[\r\n]+#pragma GCC optimize ")
    if(NOT _head MATCHES "${_known}")
        message(FATAL_ERROR "Grammar '${id}' is in ULSP_OPTIMIZED_LEXERS (cmake/Grammars.cmake), and "
            "${src_dir}/parser.c does not turn the optimiser off in the form known there. Read its "
            "first lines: without a pragma take the grammar off the list, else teach the function.")
    endif()
    set(_wrapper "${CMAKE_BINARY_DIR}/generated/parsers/${id}.c")
    file(CONFIGURE OUTPUT "${_wrapper}" @ONLY CONTENT [=[
/* Generated by cmake/Grammars.cmake. What parser.h asks of the compiler is asked here, so that
   parser.c does not find out which one it is and turns no optimiser off. */
#include "tree_sitter/parser.h"
#undef _MSC_VER
#undef __clang__
#undef __GNUC__
#include "parser.c"
/* GCC takes this back with the pragma. */
#ifndef __OPTIMIZE__
#error "the lexer is compiled without optimisation: see _ulsp_optimized_parser in cmake/Grammars.cmake"
#endif
]=])
    set(${out} "${_wrapper}" PARENT_SCOPE)
endfunction()

function(_ulsp_add_grammar id symbol src_dir)
    if(NOT EXISTS "${src_dir}/parser.c")
        message(FATAL_ERROR "Grammar '${id}': ${src_dir}/parser.c missing. The manifest "
            "row's `src` is wrong, or its pinned commit ships no generated parser.c — "
            "pin a release tag that does.")
    endif()
    _ulsp_optimized_parser(_parser "${id}" "${src_dir}")
    add_library(ts_grammar_${id} OBJECT "${_parser}")
    target_include_directories(ts_grammar_${id} PRIVATE "${src_dir}")
    target_compile_options(ts_grammar_${id} PRIVATE -O2
        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-fno-strict-aliasing>)
    ulsp_third_party_target(ts_grammar_${id})

    if(EXISTS "${src_dir}/scanner.c")
        set(_proto "${CMAKE_BINARY_DIR}/generated/scanner_prototypes/${id}.h")
        file(CONFIGURE OUTPUT "${_proto}" @ONLY CONTENT [=[
/* Generated by cmake/Grammars.cmake. */
void *@symbol@_external_scanner_create(void);
#include "tree_sitter/parser.h"
#if TREE_SITTER_SERIALIZATION_BUFFER_SIZE != 1024
#error "a scanner has another room for its state than 1024 bytes: see cmake/Grammars.cmake"
#endif
#undef TREE_SITTER_SERIALIZATION_BUFFER_SIZE
#define TREE_SITTER_SERIALIZATION_BUFFER_SIZE 1016
]=])
        set(_scanner_dir "${src_dir}")
        if(id STREQUAL "astro")
            include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/patches/astro-tag.cmake")
        endif()
        if(id STREQUAL "python")
            include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/patches/python-comment-run.cmake")
        endif()
        if(id STREQUAL "ruby")
            include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/patches/ruby-heredoc-word.cmake")
        endif()
        if(id STREQUAL "scss")
            include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/patches/scss-interpolation.cmake")
        endif()
        if(id STREQUAL "swift")
            include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/patches/swift-directive.cmake")
        endif()
        if(id MATCHES "^(astro|elm|ocaml|svelte)$")
            include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/patches/nested-text.cmake")
        endif()
        add_library(ts_grammar_${id}_scanner OBJECT "${_scanner_dir}/scanner.c")
        target_include_directories(ts_grammar_${id}_scanner PRIVATE "${_scanner_dir}" "${src_dir}")
        target_compile_options(ts_grammar_${id}_scanner PRIVATE
            $<$<NOT:$<C_COMPILER_ID:MSVC>>:-fno-strict-aliasing>
            "$<IF:$<C_COMPILER_ID:MSVC>,/FI${_proto},-include${_proto}>")
        target_link_libraries(ts_grammar_${id}_scanner PRIVATE ulsp_sanitizers)
        ulsp_third_party_target(ts_grammar_${id}_scanner)
        target_sources(ulsp_grammars PRIVATE $<TARGET_OBJECTS:ts_grammar_${id}_scanner>)
    endif()
    target_sources(ulsp_grammars PRIVATE $<TARGET_OBJECTS:ts_grammar_${id}>)
endfunction()

# Reads a JSON array of query paths into an absolute-path CMake list.
# `@<row>/<path>` lies inside that row's fetched archive; anything else is
# repo-relative (queries we author live under analysis/queries/).
function(_ulsp_json_paths out json)
    set(_paths "")
    string(JSON _n LENGTH "${json}")
    if(_n GREATER 0)
        math(EXPR _last "${_n} - 1")
        foreach(_k RANGE ${_last})
            string(JSON _p GET "${json}" ${_k})
            if(_p MATCHES "^@([^/]+)/(.+)$")
                if(NOT DEFINED ${CMAKE_MATCH_1}_SOURCE_DIR)
                    message(FATAL_ERROR "manifest query ${_p} names row '${CMAKE_MATCH_1}', "
                        "which third_party/manifest.json does not define")
                endif()
                set(_abs "${${CMAKE_MATCH_1}_SOURCE_DIR}/${CMAKE_MATCH_2}")
            else()
                set(_abs "${PROJECT_SOURCE_DIR}/${_p}")
            endif()
            if(NOT EXISTS "${_abs}")
                message(FATAL_ERROR "manifest query file ${_p} does not exist (${_abs})")
            endif()
            list(APPEND _paths "${_abs}")
        endforeach()
    endif()
    set(${out} "${_paths}" PARENT_SCOPE)
endfunction()

string(JSON _deps_n LENGTH "${ULSP_MANIFEST_JSON}" dependencies)
math(EXPR _deps_last "${_deps_n} - 1")
foreach(_i RANGE ${_deps_last})
    string(JSON _row GET "${ULSP_MANIFEST_JSON}" dependencies ${_i})
    string(JSON _langs ERROR_VARIABLE _no_langs GET "${_row}" languages)
    if(_no_langs)
        continue()
    endif()
    string(JSON _name GET "${_row}" name)
    string(JSON _langs_n LENGTH "${_langs}")
    math(EXPR _langs_last "${_langs_n} - 1")
    foreach(_j RANGE ${_langs_last})
        string(JSON _lang GET "${_langs}" ${_j})
        string(JSON _id GET "${_lang}" id)
        string(JSON _symbol GET "${_lang}" symbol)
        string(JSON _src GET "${_lang}" src)
        string(JSON _tags GET "${_lang}" tags)

        _ulsp_add_grammar(${_id} ${_symbol} "${${_name}_SOURCE_DIR}/${_src}")
        _ulsp_json_paths(ULSP_GRAMMAR_${_id}_TAGS "${_tags}")
        set(ULSP_GRAMMAR_${_id}_SYMBOL "${_symbol}")
        list(APPEND ULSP_GRAMMAR_IDS ${_id})
    endforeach()
endforeach()

# Markdown parses prose with a separate inline grammar from the same pinned
# archive. It is an implementation detail, with no file type or registry entry.
_ulsp_add_grammar(markdown_inline tree_sitter_markdown_inline
    "${grammar-markdown_SOURCE_DIR}/tree-sitter-markdown-inline/src")

foreach(_id IN LISTS ULSP_OPTIMIZED_LEXERS)
    if(NOT TARGET ts_grammar_${_id})
        message(FATAL_ERROR "ULSP_OPTIMIZED_LEXERS (cmake/Grammars.cmake) names '${_id}', and no "
            "grammar has that id. Correct the name or take it off the list.")
    endif()
endforeach()

# Generates the registry table (language id -> entry point + embedded queries) into
# `target`'s sources. Queries are compiled in as byte arrays — the shipped binary
# reads no query file at runtime. Called from the consuming directory because a
# custom command's output is only visible to targets in the directory declaring it.
function(ulsp_add_grammar_registry target)
    set(_gen "${CMAKE_CURRENT_BINARY_DIR}/generated")
    set(_spec "")
    set(_depends "")
    foreach(_id IN LISTS ULSP_GRAMMAR_IDS)
        string(REPLACE ";" "," _tags "${ULSP_GRAMMAR_${_id}_TAGS}")
        string(APPEND _spec "${_id}|${ULSP_GRAMMAR_${_id}_SYMBOL}|${_tags}\n")
        list(APPEND _depends ${ULSP_GRAMMAR_${_id}_TAGS})
    endforeach()
    target_link_libraries(${target} PRIVATE ulsp_grammars)
    # file(CONFIGURE) rewrites only on change, so a re-configure alone rebuilds nothing.
    file(CONFIGURE OUTPUT "${_gen}/grammars.spec" CONTENT "${_spec}" @ONLY)

    add_custom_command(
        OUTPUT "${_gen}/grammar_table.inc"
        COMMAND "${CMAKE_COMMAND}" -DSPEC=${_gen}/grammars.spec
                -DOUT=${_gen}/grammar_table.inc
                -P "${PROJECT_SOURCE_DIR}/cmake/EmbedQueries.cmake"
        DEPENDS "${_gen}/grammars.spec" "${PROJECT_SOURCE_DIR}/cmake/EmbedQueries.cmake"
                ${_depends}
        COMMENT "Embedding tree-sitter queries for ${target}"
        VERBATIM)
    target_sources(${target} PRIVATE "${_gen}/grammar_table.inc")
    # Static analysis configures without building; `ulsp_generated` produces every
    # generated source so clang-tidy can see them (ci.yml static job).
    if(NOT TARGET ulsp_generated)
        add_custom_target(ulsp_generated)
    endif()
    add_custom_target(${target}_generated DEPENDS "${_gen}/grammar_table.inc")
    add_dependencies(ulsp_generated ${target}_generated)
    target_include_directories(${target} PRIVATE "${_gen}")
endfunction()
