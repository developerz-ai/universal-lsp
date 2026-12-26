// Macros a C or C++ declaration carries as words: `FMT_API void f();`,
// `class FMT_API Buffer {`, `FMT_CONSTEXPR Buffer(int n) : size_(n) {`; and what else a macro
// lets stand where the grammar has no place for it (MacroSpan::Kind).
//
// The grammar runs no preprocessor and has no place for them: it reads the macro as
// the type, the type as a name, and one constructor with two initializers takes the
// class around it apart. So the parser is given spaces in their place
// (parser_pool.cpp); every byte keeps its offset. Foundation's enum macros are given
// an `enum` and their name instead, so an enum is what extraction sees. Which words
// they are is told from the text and grammar alone: one text in one language always
// parses one way. Objective-C recognizes only Foundation enums, not generic prefixes.
#ifndef ULSP_ANALYSIS_PARSE_PREFIX_MACROS_HPP
#define ULSP_ANALYSIS_PARSE_PREFIX_MACROS_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

struct MacroSpan {
    enum class Kind : std::uint8_t {
        word, // `API`
        /// In a class, a macro with its arguments and no `;`: `Q_PROPERTY(int size READ size)`.
        call,
        /// Among the parameters of what reads as a function, what names no type:
        /// `"reads a frame"` of `TEST_CASE("reads a frame") {`. No macro, and no use.
        text,
        /// `typedef NS_ENUM(NSInteger, State) { ... }`: rewritten to `enum State { ... }`.
        enum_macro,
    };

    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    Kind kind = Kind::word;
    /// Of an `enum_macro`, the bytes of its name argument, kept by the rewrite.
    std::uint32_t name_begin = 0;
    std::uint32_t name_end = 0;

    friend bool operator==(const MacroSpan&, const MacroSpan&) = default;
};

/// Those of `source`, ascending: generic prefixes in C/C++, Foundation enums in Objective-C.
std::vector<MacroSpan> prefix_macros(std::string_view source, const TSLanguage* language);

/// `language` is the C, C++ or Objective-C grammar, whose sources have them.
bool has_prefix_macros(const TSLanguage* language);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_PREFIX_MACROS_HPP
