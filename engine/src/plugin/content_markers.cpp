#include "engine/plugin/content_markers.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>

namespace ulsp::plugin {
namespace {

constexpr std::string_view any_word = "*";
constexpr std::string_view any_tokens = "...";

/// The most tokens looked at behind the start of a marker, however many `...` it has: a
/// text of nothing but such starts is still read in linear time.
constexpr int max_tokens = 256;

bool digit(char c) {
    return c >= '0' && c <= '9';
}

/// UTF-8 letters count: an identifier may hold them.
bool word_char(char c) {
    return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           static_cast<unsigned char>(c) >= 0x80;
}

/// What `Tokens` reads a string or character literal as. No part of a marker holds a space.
constexpr std::string_view literal = "a literal";

/// The tokens of C-family text whose continued lines are joined: words, numbers, `::`,
/// `literal`, and any other character by itself. Comments, preprocessor directives and
/// `[[attributes]]` are left out.
class Tokens {
public:
    explicit Tokens(std::string_view text) : text_(text) {
        if (text_.starts_with("\xEF\xBB\xBF")) {
            text_.remove_prefix(3);
        }
    }

    /// The next token; empty at the end of the text.
    std::string_view next() {
        for (;;) {
            const auto token = lex();
            if (token != "[") {
                return token;
            }
            Tokens inside = *this;
            if (inside.lex() != "[") {
                return token;
            }
            *this = inside;
            for (std::size_t open = 2; open != 0;) {
                const auto part = lex();
                if (part.empty()) {
                    return {};
                }
                open += std::size_t{part == "["};
                open -= std::size_t{part == "]"};
            }
        }
    }

private:
    char peek(std::size_t ahead = 0) const {
        return at_ + ahead < text_.size() ? text_[at_ + ahead] : '\0';
    }

    bool at(std::string_view spelled) const { return text_.substr(at_).starts_with(spelled); }

    /// `1'000'000`: the quote opens no character literal.
    bool digit_separator() const { return peek() == '\'' && word_char(peek(1)); }

    /// The next token outside comments and directives, `[[` and `]]` as any other.
    std::string_view lex() {
        bool directive = false;
        while (at_ < text_.size()) {
            const char c = peek();
            if (c == '\n') {
                line_start_ = true;
                directive = false;
                ++at_;
            } else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
                ++at_;
            } else if (!skip_comment()) {
                directive = directive || (line_start_ && (c == '#' || at("%:")));
                line_start_ = false;
                const auto token = skip_literal() ? literal : plain();
                if (!directive) {
                    return token;
                }
            }
        }
        return {};
    }

    bool skip_comment() {
        const bool block = peek(1) == '*';
        if (peek() != '/' || (!block && peek(1) != '/')) {
            return false;
        }
        const auto end = text_.find(block ? "*/" : "\n", at_ + 2);
        at_ = end == std::string_view::npos ? text_.size() : end + (block ? 2 : 0);
        return true;
    }

    /// A literal ends at its quote, or at the line's end when it has none (an
    /// apostrophe in prose under `#error`, half-typed code).
    bool skip_literal() {
        const char quote = peek();
        if (quote != '"' && quote != '\'') {
            return false;
        }
        ++at_;
        while (at_ < text_.size() && peek() != '\n') {
            const char c = text_[at_++];
            if (c == quote) {
                break;
            }
            if (c == '\\' && at_ < text_.size() && peek() != '\n') {
                ++at_;
            }
        }
        return true;
    }

    std::string_view plain() {
        const std::size_t start = at_;
        if (word_char(peek())) {
            const bool number = digit(peek());
            while (at_ < text_.size() && (word_char(peek()) || (number && digit_separator()))) {
                ++at_;
            }
            return text_.substr(start, at_ - start);
        }
        // `<::` is `<` and `::` (C++11), unless `<:` then opens `<::>` or `<:::`.
        if (at("<:") && (!at("<::") || at("<::>") || at("<:::"))) {
            at_ += 2;
            return "[";
        }
        if (at(":>")) {
            at_ += 2;
            return "]";
        }
        at_ += std::size_t{at("::") ? 2U : 1U};
        return text_.substr(start, at_ - start);
    }

    std::string_view text_;
    std::size_t at_ = 0;
    bool line_start_ = true;
};

/// `text` with every line that ends in a backslash joined to the next.
std::string joined_lines(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t kept = 0; // the end of what is in `out` or left out of it
    for (auto at = text.find('\\'); at != std::string_view::npos; at = text.find('\\', at + 1)) {
        const auto rest = text.substr(at + 1);
        const std::size_t end = rest.starts_with('\n') ? 2 : rest.starts_with("\r\n") ? 3 : 0;
        if (end != 0) {
            out += text.substr(kept, at - kept);
            kept = at + end;
        }
    }
    out += text.substr(kept);
    return out;
}

bool matches(std::string_view pattern, std::string_view token) {
    return pattern == any_word
               ? token != literal && !token.empty() && word_char(token[0]) && !digit(token[0])
               : pattern == token;
}

/// `rest` starts with `pattern`. `left`: how many tokens may still be looked at.
bool starts(std::span<const std::string> pattern, Tokens rest, int& left) {
    for (; !pattern.empty(); pattern = pattern.subspan(1)) {
        if (pattern[0] == any_tokens) {
            for (int open = 0; left > 0; --left) {
                if (open == 0 && starts(pattern.subspan(1), rest, left)) {
                    return true;
                }
                const auto token = rest.next();
                open += token == "(" || token == "[" ? 1 : token == ")" || token == "]" ? -1 : 0;
                if (token.empty() || token == ";" || token == "{" || token == "}" || open < 0) {
                    return false;
                }
            }
            return false;
        }
        if (--left < 0 || !matches(pattern[0], rest.next())) {
            return false;
        }
    }
    return true;
}

std::vector<std::string> split(std::string_view marker) {
    std::vector<std::string> out;
    for (std::size_t at = 0;;) {
        const auto end = std::min(marker.find(' ', at), marker.size());
        out.emplace_back(marker.substr(at, end - at));
        if (end == marker.size()) {
            return out;
        }
        at = end + 1;
    }
}

} // namespace

std::string_view ContentMarkers::problem(std::string_view marker) {
    const auto parts = split(marker);
    if (marker.empty()) {
        return "is empty";
    }
    if (!word_char(marker[0]) || digit(marker[0])) {
        return "does not start with a word";
    }
    if (parts.size() < 2) {
        return "is a single token, which the other language may hold too";
    }
    if (parts.back() == any_tokens) {
        return "ends in `...`, which says nothing there";
    }
    const bool tokens = std::ranges::all_of(parts, [](const std::string& part) {
        return !part.empty() && (part == any_tokens || Tokens(part).next() == part);
    });
    return tokens ? "" : "is not tokens with one space between them";
}

ContentMarkers::ContentMarkers(const std::vector<std::string>& markers) {
    for (const std::string& marker : markers) {
        if (const auto wrong = problem(marker); !wrong.empty()) {
            throw core::ConfigError("plugin::ContentMarkers",
                                    "marker \"" + marker + "\" " + std::string(wrong),
                                    "write it like \"class * {\"");
        }
        auto parts = split(marker);
        auto& alike = markers_[parts.front()];
        parts.erase(parts.begin());
        alike.push_back(std::move(parts));
    }
}

bool ContentMarkers::found_in(std::string_view text) const {
    std::string joined;
    if (text.find("\\\n") != std::string_view::npos ||
        text.find("\\\r\n") != std::string_view::npos) {
        joined = joined_lines(text);
        text = joined;
    }
    Tokens tokens(text);
    for (auto token = tokens.next(); !token.empty(); token = tokens.next()) {
        const auto alike = markers_.find(token);
        if (alike == markers_.end()) {
            continue;
        }
        for (const auto& rest : alike->second) {
            int left = max_tokens;
            if (starts(rest, tokens, left)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace ulsp::plugin
