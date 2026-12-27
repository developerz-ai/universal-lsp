// The tokens of TypeScript that a scan of its text has to tell apart: what is quoted, a comment,
// and a `/` that opens a regular expression from one that divides.
#ifndef ULSP_ANALYSIS_SRC_PARSE_TS_TOKENS_HPP
#define ULSP_ANALYSIS_SRC_PARSE_TS_TOKENS_HPP

#include <cstddef>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

inline constexpr auto kNowhere = std::string_view::npos;

inline bool word_byte(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           c == '$' || static_cast<unsigned char>(c) >= 0x80U;
}

inline bool one_of(std::string_view all, char c) {
    return all.find(c) != std::string_view::npos;
}

/// Where the word at `at` ends; `at` for none.
std::size_t word_end(std::string_view text, std::size_t at);

/// Past the string that the quote at `at` opens. It ends with its line: `don't` in the text of an
/// element opens one that no quote closes.
std::size_t past_string(std::string_view text, std::size_t at);

/// Past the comment that begins at `at`: `at` where none does, npos where it has no end.
std::size_t past_comment(std::string_view text, std::size_t at);

/// Past the regular expression that the `/` at `at` opens; `at + 1` where its line has no end of
/// one near: a line of nothing but `/[` is not read once for each.
std::size_t past_expression(std::string_view text, std::size_t at);

/// What the tokens read so far say of a `/`: whether it opens a regular expression, or divides.
class Behind {
public:
    /// A value may begin here, a regular expression too: not behind a value, nor in `</p>`.
    bool wants_value() const;

    /// Behind the token from `begin` to `end` now. A word is only kept: few are asked about.
    void took(std::string_view text, std::size_t begin, std::size_t end);

    /// Behind a template, which is a value.
    void took_template() {
        wants_ = member_ = false;
        word_ = {};
    }

private:
    bool wants_ = true;
    bool member_ = false;    // behind the `.` of `box.return`
    std::string_view word_;  // the token, where it is a word and no member's name
    std::vector<bool> open_; // of each `(` around, whether one of kHeads is before it
};

/// Past the template that the backtick at `at` opens, with the code in its `${}` and the templates
/// in that; npos where it has no end.
std::size_t past_template(std::string_view text, std::size_t at);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_SRC_PARSE_TS_TOKENS_HPP
