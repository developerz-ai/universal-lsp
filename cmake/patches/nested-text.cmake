# Four of the pinned scanners call themselves for a comment in a comment (OCaml, Elm) or a template
# string in a template string (Svelte, Astro), as deep as the file is long: 120 KB of `(*` are more
# than a thread's 1 MiB of stack. They are loops now, which end every token where the calls did:
# the comments are counted, OCaml's as upstream does it (3b2e14e, after the pin: goes with the next
# release), and the open braces of each `${` are kept in a list.
#
# What Svelte's and Astro's take for JavaScript they read to its last brace, whatever that has in it: a
# quote, a brace or a backtick in a comment, behind a `\` or in a regex is none. One that was taken for
# the start of a string took the rest of the file.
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

# A `/` behind a value divides, and behind what waits for one it opens a regex: a sign, or a word as
# `return`. Without its end on the line it was none.
set(_regex [=[
// What stands last is a character, or a word: LAST_WORD and a number that its letters make. LAST_ENDED
// once there is white space behind it, of a word and of a `+` or `-`: `a++` is one sign, `a + +b` two.
enum { LAST_WORD = 1 << 30, LAST_ENDED = 1 << 29 };

static inline int32_t with_letter(int32_t word, int32_t c) {
    return LAST_WORD | (int32_t)(((uint32_t)word * 31u + (uint32_t)c) & (LAST_ENDED - 1u));
}

static inline bool waits_for_value(int32_t word) {
    static const char *const words[] = {"await", "case",   "delete", "do",     "else",
                                        "in",    "new",    "of",     "return", "instanceof",
                                        "throw", "typeof", "void",   "yield"};
    for (unsigned i = 0; i < sizeof words / sizeof *words; ++i) {
        int32_t made = 0;
        for (const char *c = words[i]; *c; ++c) {
            made = with_letter(made & (LAST_ENDED - 1), *c);
        }
        if (made == (word & ~LAST_ENDED)) {
            return true;
        }
    }
    return false;
}

// Not behind a `<` or a `>`: that `/` is a tag's, and stands before a text.
static inline bool opens_regex(int32_t last) {
    if (last & LAST_WORD) {
        return waits_for_value(last);
    }
    switch (last & ~LAST_ENDED) {
        case 0: case '(': case ',': case '=': case ':': case '[': case '!': case '&': case '|':
        case '?': case '{': case ';': case '+': case '-': case '*': case '%': case '^': case '~':
            return true;
        default:
            return false;
    }
}

// What stands last once `c` does: no white space, of `=>` the `=`, and of TypeScript's `a!` the `a`.
static inline int32_t last_with(int32_t last, int32_t c) {
    if (iswspace(c)) {
        return (last & LAST_WORD) || last == '+' || last == '-' ? last | LAST_ENDED : last;
    }
    if ((c == '+' || c == '-') && last == c) {
        return ')'; // `a++` is a value, and no regex follows `++` where it comes first
    }
    bool value = last & LAST_WORD ? !waits_for_value(last) : last == ')' || last == ']';
    if ((c == '>' && last == '=') || (c == '!' && value)) {
        return last;
    }
    if (c == '_' || c == '$' || c > 127 || iswalnum(c)) {
        bool goes_on = (last & LAST_WORD) && !(last & LAST_ENDED);
        // `a.in` is no word of the language.
        return with_letter(goes_on ? last & (LAST_ENDED - 1) : last == '.', c);
    }
    return c;
}

static inline void scan_regex(TSLexer *lexer) {
    bool in_class = false; // `[/]`
    while (lexer->lookahead && lexer->lookahead != '\n') {
        int32_t c = lexer->lookahead;
        lexer->advance(lexer, false);
        if (c == '\\' && lexer->lookahead != '\n') {
            lexer->advance(lexer, false);
        } else if (c == '[' || c == ']') {
            in_class = c == '[';
        } else if (c == '/' && !in_class) {
            return;
        }
    }
}

]=])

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
    _ulsp_replace_nested("static bool scan_javascript_template_string(TSLexer *lexer);\n"
        "${_regex}static bool scan_javascript_template_string(TSLexer *lexer);\n")
    # In the braces of `{#if a}` and the parentheses of `{#snippet a()}`.
    _ulsp_replace_nested([=[
    while (!lexer->eof(lexer)) {
        switch (lexer->lookahead) {
]=] [=[
    int32_t last = 0;
    int32_t here = ' ';
    while (!lexer->eof(lexer)) {
        last = last_with(last, here);
        here = lexer->lookahead;
        switch (lexer->lookahead) {
]=])
    _ulsp_replace_nested([=[
                    scan_javascript_line_comment(lexer);
                }
]=] [=[
                    scan_javascript_line_comment(lexer);
                } else if (opens_regex(last)) {
                    scan_regex(lexer);
                }
]=])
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
    int32_t last = 0; // of the code
    while (lexer->lookahead && !ended) {
        int32_t c = lexer->lookahead;
        if (!in_text && (c == '\'' || c == '"')) {
            scan_javascript_quoted_string(lexer, c);
            last = c;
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
                c = 0;
            }
        } else if (c == '/' && lexer->lookahead == '*') {
            scan_javascript_block_comment(lexer);
            continue;
        } else if (c == '/' && lexer->lookahead == '/') {
            scan_javascript_line_comment(lexer);
            continue;
        } else if (c == '/' && opens_regex(last)) {
            scan_regex(lexer);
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
        last = last_with(last, c);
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
    int32_t last = 0; // of the code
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
            last = c;
            continue;
        }
        lexer->advance(lexer, false);
        if (in == Text) {
            if (c == '\\') {
                lexer->advance(lexer, false);
            } else if (c == '`') {
                if (braces.size == 0) {
                    break;
                }
                in = Code;
                last = c;
            } else if (c == '$' && lexer->lookahead == '{') {
                lexer->advance(lexer, false);
                lexer->mark_end(lexer);
                array_push(&braces, 0);
                in = Code;
                last = 0;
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
                continue;
            } else if (c == '/' && lexer->lookahead == '*') {
                lexer->advance(lexer, false); // `/*/` is open
                in = BlockComment;
                continue;
            } else if (c == '/' && opens_regex(last)) {
                scan_regex(lexer);
            }
            last = last_with(last, c);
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
    _ulsp_replace_nested("static inline void scan_js_string(TSLexer *lexer);\n"
        "${_regex}static inline void scan_js_string(TSLexer *lexer);\n")
    # In the frontmatter and in an attribute's braces.
    _ulsp_replace_nested([=[
    enum CommentState in_comment = NotInComment;
]=] [=[
    enum CommentState in_comment = NotInComment;
    int32_t last = 0;
]=])
    _ulsp_replace_nested([=[
                lexer->lookahead == '`') {
                scan_js_string(lexer);
                continue;
            }
]=] [=[
                lexer->lookahead == '`') {
                last = lexer->lookahead;
                scan_js_string(lexer);
                continue;
            }
]=])
    _ulsp_replace_nested([=[
                } else if (lexer->lookahead == '*') {
                    in_comment = MultiLine;
                }
                continue;
            }
]=] [=[
                } else if (lexer->lookahead == '*') {
                    in_comment = MultiLine;
                    lexer->advance(lexer, false); // `/*/` is open
                } else if (opens_regex(last)) {
                    scan_regex(lexer);
                    last = '/';
                }
                continue;
            }
            last = last_with(last, lexer->lookahead);
]=])
    # In the braces between elements.
    _ulsp_replace_nested([=[
    bool there_is_text = false;

]=] [=[
    bool there_is_text = false;
    int32_t last = '>';
    int32_t here = ' ';

]=])
    _ulsp_replace_nested([=[
        if(lexer->lookahead == '{' || lexer->lookahead == '}') {
            // Start]=] [=[
        last = last_with(last, here);
        here = lexer->lookahead;
        if(lexer->lookahead == '{' || lexer->lookahead == '}') {
            // Start]=])
    _ulsp_replace_nested([=[
                // multiline comment
                while (lexer->lookahead != '\0') {
                    advance(lexer);
                    if (lexer->lookahead == '*') {
                        advance(lexer);
                        if (lexer->lookahead == '/') {
                            // end of multi-line comment
                            advance(lexer);
                            break;
                        }
                    }
                }
            }
]=] [=[
                advance(lexer);
                while (lexer->lookahead != '\0') {
                    bool star = lexer->lookahead == '*';
                    advance(lexer);
                    if (star && lexer->lookahead == '/') { // of `**/` too
                        advance(lexer);
                        break;
                    }
                }
            } else if (opens_regex(last)) {
                scan_regex(lexer);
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
