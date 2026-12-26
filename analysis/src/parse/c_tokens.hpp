// The tokens of C-family text, for what is told from the text alone (prefix_macros.cpp).
#ifndef ULSP_ANALYSIS_SRC_PARSE_C_TOKENS_HPP
#define ULSP_ANALYSIS_SRC_PARSE_C_TOKENS_HPP

#include "analysis/parse/prefix_macros.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::analysis::parse {

using Text = std::string_view;

inline bool word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           static_cast<unsigned char>(c) >= 0x80;
}

struct Token {
    MacroSpan at;
    Text text; // empty: the end of the text
    bool word = false;
    bool first = false; // after a directive: nothing before it is its line's
};

/// `FMT_API`, `_WARN_UNUSED_`: three characters or more, capitals, digits and `_`, a capital
/// before any digit.
inline bool capitals(const Token& t) {
    const auto first = t.text.find_first_not_of('_');
    return t.word && t.text.size() >= 3 && first != Text::npos && t.text[first] >= 'A' &&
           t.text[first] <= 'Z' && std::ranges::all_of(t.text, [](char c) {
               return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
           });
}

/// The tokens of C-family text: comments, directives and literals' insides left out.
class Tokens {
public:
    explicit Tokens(Text source) : source_(source) {}

    /// The same text, read on from `at`.
    Tokens from(std::uint32_t at) const {
        auto out = *this;
        out.at_ = at;
        out.line_ = false;
        return out;
    }

    Token next() {
        bool directive = skip();
        const auto begin = at_;
        if (at_ >= source_.size()) {
            return {.at = {begin, begin}, .text = {}, .word = false, .first = directive};
        }
        const char c = source_[at_];
        const bool number = c >= '0' && c <= '9';
        if (number) {
            digits();
        } else if (word_char(c)) {
            while (at_ < source_.size() && word_char(source_[at_])) {
                ++at_;
            }
            if (at_ < source_.size() && source_[at_] == '"' && source_[at_ - 1] == 'R') {
                raw_string();
                return {.at = {begin, at_}, .text = "\"", .word = false, .first = directive};
            }
        } else if (c == '"' || c == '\'') {
            literal(c);
            return {.at = {begin, at_}, .text = "\"", .word = false, .first = directive};
        } else {
            at_ += source_.substr(at_).starts_with("::") ? 2U : 1U;
        }
        return {.at = {begin, at_},
                .text = source_.substr(begin, at_ - begin),
                .word = !number && word_char(c),
                .first = directive};
    }

private:
    /// To the next token; true when a directive was passed, or this is the start.
    bool skip() {
        bool directive = at_ == 0;
        while (at_ < source_.size()) {
            const auto rest = source_.substr(at_);
            if (rest[0] == '\n') {
                line_ = true;
                ++at_;
            } else if (rest[0] == ' ' || rest[0] == '\t' || rest[0] == '\r' || rest[0] == '\\') {
                ++at_;
            } else if (rest.starts_with("//")) {
                to_line_end();
            } else if (rest.starts_with("/*")) {
                const auto end = rest.find("*/", 2);
                at_ = end == Text::npos ? size() : at_ + static_cast<std::uint32_t>(end) + 2;
            } else if (rest[0] == '#' && line_) {
                to_line_end();
                directive = true;
            } else {
                break;
            }
        }
        line_ = false;
        return directive;
    }

    /// A number, `1'000` and `0x1.8p3` too.
    void digits() {
        while (at_ < source_.size() && (word_char(source_[at_]) || source_[at_] == '.' ||
                                        (source_[at_] == '\'' && at_ + 1 < source_.size() &&
                                         word_char(source_[at_ + 1])))) {
            ++at_;
        }
    }

    void to_line_end() {
        while (at_ < source_.size() && source_[at_] != '\n') {
            const auto rest = source_.substr(at_);
            if (rest.starts_with("/*")) { // a comment carries a directive on
                const auto end = rest.find("*/", 2);
                at_ = end == Text::npos ? size() : at_ + static_cast<std::uint32_t>(end) + 2;
                continue;
            }
            at_ += rest.starts_with("\\\n") ? 2U : rest.starts_with("\\\r\n") ? 3U : 1U;
        }
        at_ = std::min(at_, size());
    }

    void literal(char quote) {
        ++at_;
        while (at_ < source_.size() && source_[at_] != quote && source_[at_] != '\n') {
            at_ += source_[at_] == '\\' ? 2U : 1U;
        }
        at_ = std::min(at_ + 1, size());
    }

    void raw_string() {
        const auto open = source_.find('(', at_);
        if (open == Text::npos || open - at_ > 17) {
            literal('"');
            return;
        }
        const auto close = ")" + std::string(source_.substr(at_ + 1, open - at_ - 1)) + "\"";
        const auto end = source_.find(close, open);
        at_ = end == Text::npos ? size() : static_cast<std::uint32_t>(end + close.size());
    }

    std::uint32_t size() const { return static_cast<std::uint32_t>(source_.size()); }

    Text source_;
    std::uint32_t at_ = 0;
    bool line_ = true;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_SRC_PARSE_C_TOKENS_HPP
