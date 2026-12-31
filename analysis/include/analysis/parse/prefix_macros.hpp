// Macros a C or C++ declaration carries as words: `FMT_API void f();`,
// `class FMT_API Buffer {`, `void f() EXCLUDES(mu);`; and what else a macro
// lets stand where the grammar has no place for it (MacroSpan::Kind).
//
// The grammar runs no preprocessor and has no place for them: it reads the macro as
// the type, the type as a name, and one constructor with two initializers takes the
// class around it apart. So the parser is given spaces in their place
// (parser_pool.cpp); every byte keeps its offset. Which words they are is told from
// the text alone, and from nothing outside the file: one text always parses one way.
#ifndef ULSP_ANALYSIS_PARSE_PREFIX_MACROS_HPP
#define ULSP_ANALYSIS_PARSE_PREFIX_MACROS_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

struct MacroSpan {
    enum class Kind : std::uint8_t {
        word, // `API`
        /// In a class, a macro with its arguments and no `;`: `Q_PROPERTY(int size READ size)`.
        call,
        /// Among the parameters of what reads as a function, what names no type:
        /// `"reads a frame"` of `TEST_CASE("reads a frame") {`. No macro, and no use. So is
        /// what else an enum's macro has around its name (enum_macros.hpp).
        text,
        /// The `typedef` of `typedef NS_ENUM(long, State) {`: the parser reads `enum` there.
        enum_,
        /// The `auto` of C23's `auto it = get();`: the parser reads `char` there (c_auto.hpp).
        char_,
        /// The `using` of TypeScript's `using file = open();`: it reads `const` (ts_unread.hpp).
        const_,
        /// The blank before a member of a TypeScript type that begins with `<`: it reads `;`.
        semicolon,
        /// Beside what is declared, a macro with its arguments, which are values: `GUARDED_BY(mu)`
        /// of `int n GUARDED_BY(mu);`.
        given,
    };

    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    Kind kind = Kind::word;

    friend bool operator==(const MacroSpan&, const MacroSpan&) = default;
};

/// Those of `source`, ascending: what a declaration does without, and a statement that is
/// nothing but one (`UNLOCK`, and no `;`). `c`: it is C, whose structs have no functions.
std::vector<MacroSpan> prefix_macros(std::string_view source, bool c = false);

/// What the parser of `language` is not shown of `source`, ascending: in C and C++ those and
/// an enum's (enum_macros.hpp), in C the `auto` that is a type (c_auto.hpp), in Objective-C an
/// enum's, in Go the `new` of a value (go_new.hpp), in TypeScript and JavaScript three forms
/// (ts_unread.hpp), in any other language nothing.
std::vector<MacroSpan> unseen_macros(const TSLanguage* language, std::string_view source);

/// `source` as the parser is given it: `macros` are spaces, or the word of their kind. Every other
/// byte is the same, and so is every line's end.
std::string without_macros(std::string_view source, std::span<const MacroSpan> macros);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_PREFIX_MACROS_HPP
