# Tree-sitter grammars, one static library `ts_grammar_<id>` per language, built
# from the generated parser.c (+ hand-written scanner.c) committed under
# third_party/grammars/. The language list is read from third_party/manifest.json
# — the manifest is the single source of truth; nothing here names a language.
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

set(_manifest_file "${ULSP_THIRD_PARTY}/manifest.json")
set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_manifest_file}")
file(READ "${_manifest_file}" _manifest)

# Ids in manifest order; per id: ULSP_GRAMMAR_<id>_SYMBOL / _TAGS / _HIGHLIGHTS.
set(ULSP_GRAMMAR_IDS "")

function(_ulsp_add_grammar id src_dir)
    if(NOT EXISTS "${src_dir}/parser.c")
        message(FATAL_ERROR "Grammar '${id}': ${src_dir}/parser.c missing. The manifest "
            "row's `src` is wrong, or third_party/ is stale: bun run scripts/vendor/sync.ts")
    endif()
    add_library(ts_grammar_${id} STATIC "${src_dir}/parser.c")
    target_include_directories(ts_grammar_${id} PRIVATE "${src_dir}")
    target_compile_options(ts_grammar_${id} PRIVATE -O2
        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-fno-strict-aliasing>)
    ulsp_vendored_target(ts_grammar_${id})

    if(EXISTS "${src_dir}/scanner.c")
        add_library(ts_grammar_${id}_scanner OBJECT "${src_dir}/scanner.c")
        target_include_directories(ts_grammar_${id}_scanner PRIVATE "${src_dir}")
        target_compile_options(ts_grammar_${id}_scanner PRIVATE
            $<$<NOT:$<C_COMPILER_ID:MSVC>>:-fno-strict-aliasing>)
        target_link_libraries(ts_grammar_${id}_scanner PRIVATE ulsp_sanitizers)
        ulsp_vendored_target(ts_grammar_${id}_scanner)
        target_sources(ts_grammar_${id} PRIVATE $<TARGET_OBJECTS:ts_grammar_${id}_scanner>)
    endif()
endfunction()

# Reads a JSON array of repo-relative paths into an absolute-path CMake list.
function(_ulsp_json_paths out json)
    set(_paths "")
    string(JSON _n LENGTH "${json}")
    if(_n GREATER 0)
        math(EXPR _last "${_n} - 1")
        foreach(_k RANGE ${_last})
            string(JSON _p GET "${json}" ${_k})
            if(NOT EXISTS "${PROJECT_SOURCE_DIR}/${_p}")
                message(FATAL_ERROR "manifest query file ${_p} does not exist")
            endif()
            list(APPEND _paths "${PROJECT_SOURCE_DIR}/${_p}")
        endforeach()
    endif()
    set(${out} "${_paths}" PARENT_SCOPE)
endfunction()

string(JSON _deps_n LENGTH "${_manifest}" dependencies)
math(EXPR _deps_last "${_deps_n} - 1")
foreach(_i RANGE ${_deps_last})
    string(JSON _row GET "${_manifest}" dependencies ${_i})
    string(JSON _langs ERROR_VARIABLE _no_langs GET "${_row}" languages)
    if(_no_langs)
        continue()
    endif()
    string(JSON _path GET "${_row}" path)
    string(JSON _langs_n LENGTH "${_langs}")
    math(EXPR _langs_last "${_langs_n} - 1")
    foreach(_j RANGE ${_langs_last})
        string(JSON _lang GET "${_langs}" ${_j})
        string(JSON _id GET "${_lang}" id)
        string(JSON _symbol GET "${_lang}" symbol)
        string(JSON _src GET "${_lang}" src)
        string(JSON _tags GET "${_lang}" tags)
        string(JSON _highlights GET "${_lang}" highlights)

        _ulsp_add_grammar(${_id} "${PROJECT_SOURCE_DIR}/${_path}/${_src}")
        _ulsp_json_paths(ULSP_GRAMMAR_${_id}_TAGS "${_tags}")
        _ulsp_json_paths(ULSP_GRAMMAR_${_id}_HIGHLIGHTS "${_highlights}")
        set(ULSP_GRAMMAR_${_id}_SYMBOL "${_symbol}")
        list(APPEND ULSP_GRAMMAR_IDS ${_id})
    endforeach()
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
        string(REPLACE ";" "," _hl "${ULSP_GRAMMAR_${_id}_HIGHLIGHTS}")
        string(APPEND _spec "${_id}|${ULSP_GRAMMAR_${_id}_SYMBOL}|${_tags}|${_hl}\n")
        list(APPEND _depends ${ULSP_GRAMMAR_${_id}_TAGS} ${ULSP_GRAMMAR_${_id}_HIGHLIGHTS})
        target_link_libraries(${target} PRIVATE ts_grammar_${_id})
    endforeach()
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
