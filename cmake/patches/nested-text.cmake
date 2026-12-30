# Four of the pinned scanners call themselves for a comment in a comment (OCaml, Elm) or a template
# string in a template string (Svelte, Astro), as deep as the file is long: 120 KB of `(*` are more
# than a thread's 1 MiB of stack. They are loops now, which end every token where the calls did:
# the comments are counted, OCaml's as upstream does it (3b2e14e, after the pin: goes with the next
# release), and the open braces of each `${` are kept in a list.
# Regression: tests/analysis/nested_text_test.cpp.
function(_ulsp_replace_nested before after)
    string(FIND "${_nested_source}" "${before}" _pos)
    if(_pos EQUAL -1)
        message(FATAL_ERROR "The ${id} scanner no longer matches the nested-text patch: ${before}")
    endif()
    string(REPLACE "${before}" "${after}" _nested_source "${_nested_source}")
    set(_nested_source "${_nested_source}" PARENT_SCOPE)
endfunction()

# What stands from `from` on, and before `to`.
function(_ulsp_replace_range from to after)
    string(FIND "${_nested_source}" "${from}" _begin)
    string(FIND "${_nested_source}" "${to}" _end)
    if(_begin EQUAL -1 OR _end LESS _begin)
        message(FATAL_ERROR "The ${id} scanner no longer matches the nested-text patch: ${from}")
    endif()
    string(SUBSTRING "${_nested_source}" 0 ${_begin} _head)
    string(SUBSTRING "${_nested_source}" ${_end} -1 _tail)
    set(_nested_source "${_head}${after}${_tail}" PARENT_SCOPE)
endfunction()

set(_nested_file "${src_dir}/scanner.c")
if(id STREQUAL "ocaml")
    cmake_path(SET _nested_file NORMALIZE "${src_dir}/../../../common/scanner.h")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_nested_file}")
file(READ "${_nested_file}" _nested_source)

if(id STREQUAL "ocaml")
    _ulsp_replace_nested([=[
  int32_t last = 0;

  if (lexer->lookahead != '*') return false;
]=] [=[
  int32_t last = 0;
  uint32_t depth = 0;

  if (lexer->lookahead != '*') return false;
]=])
    _ulsp_replace_nested([=[
        scan_comment(scanner, lexer);
        break;
]=] [=[
        if (lexer->lookahead == '*') {
          advance(lexer);
          depth++;
        }
        break;
]=])
    _ulsp_replace_nested([=[
        if (lexer->lookahead == ')') {
          advance(lexer);
          return true;
        }
]=] [=[
        if (lexer->lookahead == ')') {
          advance(lexer);
          if (depth == 0) return true;
          depth--;
        }
]=])
elseif(id STREQUAL "elm")
    _ulsp_replace_nested([=[
    while (true) {
        switch (lexer->lookahead) {
            case '{':
                scan_block_comment(lexer);
                break;
            case '-':
                advance(lexer);
                if (lexer->lookahead == '}') {
                    advance(lexer);
                    return true;
                }
                break;
]=] [=[
    unsigned depth = 0;
    while (true) {
        switch (lexer->lookahead) {
            case '{':
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '-') {
                    advance(lexer);
                    depth++;
                }
                break;
            case '-':
                advance(lexer);
                if (lexer->lookahead == '}') {
                    advance(lexer);
                    if (depth == 0) {
                        return true;
                    }
                    depth--;
                }
                break;
]=])
elseif(id STREQUAL "svelte")
    _ulsp_replace_range("static bool scan_javascript_balanced_brace(TSLexer *lexer) {"
        "// When you see a single or double quote that starts a string" "")
    _ulsp_replace_range("static bool scan_javascript_template_string(TSLexer *lexer) {"
        "static bool scan_raw_text(" [=[
static bool scan_javascript_template_string(TSLexer *lexer) {
    if (lexer->lookahead != '`') {
        return false;
    }
    advance(lexer);
    Array(uint32_t) braces = array_new(); // of each `${` that is open: those open inside of it
    bool in_text = true;
    bool ended = false;
    while (lexer->lookahead && !ended) {
        int32_t c = lexer->lookahead;
        if (!in_text && (c == '\'' || c == '"')) {
            scan_javascript_quoted_string(lexer, c);
            continue;
        }
        advance(lexer);
        if (c == '\\') {
            advance(lexer);
        } else if (c == '`') {
            ended = in_text && braces.size == 0;
            in_text = !in_text;
        } else if (in_text) {
            if (c == '$' && lexer->lookahead == '{') {
                advance(lexer);
                array_push(&braces, 0);
                in_text = false;
            }
        } else if (c == '{') {
            ++*array_back(&braces);
        } else if (c == '}') {
            if (*array_back(&braces) == 0) {
                (void)array_pop(&braces);
                in_text = true;
            } else {
                --*array_back(&braces);
            }
        }
    }
    array_delete(&braces);
    return ended;
}

]=])
elseif(id STREQUAL "astro")
    # As scan_js_expr_with_delimiter(lexer, EndCurly) reads the expression, mark_end() and all.
    _ulsp_replace_range("static inline void scan_js_backtick_string(TSLexer *lexer) {"
        "static inline void scan_js_string(TSLexer *lexer) {" [=[
static inline void scan_js_string(TSLexer *lexer);

static inline void scan_js_backtick_string(TSLexer *lexer) {
    Array(uint32_t) braces = array_new(); // of each `${` that is open: those open inside of it
    enum { Text, Code, LineComment, BlockComment } in = Text;
    lexer->advance(lexer, false);
    while (lexer->lookahead != '\0') {
        int32_t c = lexer->lookahead;
        if (in == Code || (in == LineComment && c == '\n')) {
            lexer->mark_end(lexer);
        }
        if (in == Code && (c == '"' || c == '\'')) {
            scan_js_string(lexer);
            continue;
        }
        lexer->advance(lexer, false);
        if (in == Text) {
            if (c == '`') {
                if (braces.size == 0) {
                    break;
                }
                in = Code;
            } else if (c == '$' && lexer->lookahead == '{') {
                lexer->advance(lexer, false);
                lexer->mark_end(lexer);
                array_push(&braces, 0);
                in = Code;
            }
        } else if (in == Code) {
            if (c == '`') {
                in = Text;
            } else if (c == '{') {
                ++*array_back(&braces);
            } else if (c == '}') {
                if (*array_back(&braces) == 0) {
                    (void)array_pop(&braces);
                    in = Text;
                } else {
                    --*array_back(&braces);
                }
            } else if (c == '/' && lexer->lookahead == '/') {
                in = LineComment;
            } else if (c == '/' && lexer->lookahead == '*') {
                in = BlockComment;
            }
        } else if (in == LineComment && c == '\n') {
            in = Code;
        } else if (in == BlockComment && c == '*' && lexer->lookahead == '/') {
            lexer->advance(lexer, false);
            in = Code;
        }
    }
    array_delete(&braces);
}

]=])
endif()

if(id STREQUAL "ocaml") # its scanner.c includes "../../../common/scanner.h"
    set(_scanner_dir "${CMAKE_BINARY_DIR}/generated/ocaml_scanner/grammars/ocaml/src")
    configure_file("${src_dir}/scanner.c" "${_scanner_dir}/scanner.c" COPYONLY)
    file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/generated/ocaml_scanner/common/scanner.h"
        CONTENT "${_nested_source}" @ONLY)
else()
    set(_scanner_dir "${CMAKE_BINARY_DIR}/generated/${id}_scanner")
    file(CONFIGURE OUTPUT "${_scanner_dir}/scanner.c" CONTENT "${_nested_source}" @ONLY)
endif()
