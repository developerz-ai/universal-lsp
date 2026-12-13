#include "engine/plugin/content_markers.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::plugin {
namespace {

constexpr std::string_view any_word = "*";

bool digit(char c) {
    return c >= '0' && c <= '9';
}

/// UTF-8 letters count: an identifier may hold them.
bool word_char(char c) {
    return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           static_cast<unsigned char>(c) >= 0x80;
}

/// The tokens of C-family text: words, numbers, `::`, and any other character by itself.
class Tokens {
public:
    explicit Tokens(std::string_view text) : text_(text) {
        if (text_.starts_with("\xEF\xBB\xBF")) {
            text_.remove_prefix(3);
        }
    }

    /// The next token; empty at the end of the text.
    std::string_view next() {
        skip_to_code();
        const std::size_t start = at_;
        if (start == text_.size()) {
            return {};
        }
        if (word_char(text_[start])) {
            const bool number = digit(text_[start]);
            while (at_ < text_.size() && (word_char(text_[at_]) || (number && digit_separator()))) {
                ++at_;
            }
        } else {
            at_ += std::size_t{text_.substr(start).starts_with("::") ? 2U : 1U};
        }
        return text_.substr(start, at_ - start);
    }

private:
    char peek(std::size_t ahead = 0) const {
        return at_ + ahead < text_.size() ? text_[at_ + ahead] : '\0';
    }

    /// `1'000'000`: the quote opens no character literal.
    bool digit_separator() const { return peek() == '\'' && word_char(peek(1)); }

    /// At a backslash that joins this line to the next: its length, else 0.
    std::size_t continuation() const {
        if (peek() != '\\') {
            return 0;
        }
        return peek(1) == '\n' ? 2 : (peek(1) == '\r' && peek(2) == '\n') ? 3 : 0;
    }

    bool skip_comment() {
        if (peek() != '/' || (peek(1) != '/' && peek(1) != '*')) {
            return false;
        }
        if (peek(1) == '*') {
            const auto end = text_.find("*/", at_ + 2);
            at_ = end == std::string_view::npos ? text_.size() : end + 2;
            return true;
        }
        skip_line([] { return false; });
        return true;
    }

    /// To the newline that ends this line (kept), over the ones it continues across.
    template <typename Skip>
    void skip_line(Skip skip) {
        while (at_ < text_.size() && text_[at_] != '\n') {
            if (const auto joined = continuation(); joined != 0) {
                at_ += joined;
            } else if (!skip()) {
                ++at_;
            }
        }
    }

    /// A literal ends at its quote, or at the line's end when it has none (an
    /// apostrophe in prose under `#error`, half-typed code).
    bool skip_literal() {
        const char quote = peek();
        if (quote != '"' && quote != '\'') {
            return false;
        }
        ++at_;
        while (at_ < text_.size() && text_[at_] != '\n') {
            if (text_[at_] == '\\') {
                const auto joined = continuation();
                at_ = std::min(at_ + std::max<std::size_t>(joined, 2), text_.size());
            } else if (text_[at_++] == quote) {
                break;
            }
        }
        return true;
    }

    void skip_to_code() {
        while (at_ < text_.size()) {
            const char c = text_[at_];
            if (c == '\n') {
                line_start_ = true;
                ++at_;
            } else if (c == ' ' || c == '\t' || c == '\r') {
                ++at_;
            } else if (c == '#' && line_start_) {
                skip_line([this] { return skip_comment(); });
            } else if (!skip_comment()) {
                line_start_ = false;
                if (!skip_literal()) {
                    return;
                }
            }
        }
    }

    std::string_view text_;
    std::size_t at_ = 0;
    bool line_start_ = true;
};

bool matches(std::string_view pattern, std::string_view token) {
    return pattern == token ||
           (pattern == any_word && !token.empty() && word_char(token[0]) && !digit(token[0]));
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
    const bool tokens = std::ranges::all_of(parts, [](const std::string& part) {
        return !part.empty() && Tokens(part).next() == part;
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
        markers_.push_back(split(marker));
    }
}

bool ContentMarkers::found_in(std::string_view text) const {
    Tokens tokens(text);
    for (auto token = tokens.next(); !token.empty(); token = tokens.next()) {
        for (const auto& marker : markers_) {
            if (token != marker[0]) {
                continue;
            }
            Tokens rest = tokens;
            if (std::all_of(marker.begin() + 1, marker.end(), [&](const std::string& pattern) {
                    return matches(pattern, rest.next());
                })) {
                return true;
            }
        }
    }
    return false;
}

} // namespace ulsp::plugin
