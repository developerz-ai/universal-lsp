#include "analysis/parse/go_new.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace ulsp::analysis::parse {
namespace {

bool digit(char c) {
    return c >= '0' && c <= '9';
}

bool word_byte(char c) {
    return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           static_cast<unsigned char>(c) >= 0x80U;
}

class Scan {
public:
    explicit Scan(std::string_view source) : text_(source) {}

    std::vector<MacroSpan> run() {
        std::vector<MacroSpan> out;
        std::string_view last; // the word or character before
        for (std::size_t at = code(0); at < text_.size(); at = code(at)) {
            const auto begin = at;
            at = token_end(at);
            const auto token = text_.substr(begin, at - begin);
            if (token == "new" && last == "func") {
                return {}; // this file's own
            }
            const bool named = declares_a_method(last);
            nest(token, last);
            if (token == "new" && last != "." && !named && gives_a_value(at)) {
                out.push_back({.begin = static_cast<std::uint32_t>(begin),
                               .end = static_cast<std::uint32_t>(at),
                               .kind = MacroSpan::Kind::text});
            }
            last = token;
        }
        return out;
    }

private:
    enum class Open : std::uint8_t { other, after_func, interface };

    /// Notes the bracket `token` opens or shuts.
    void nest(std::string_view token, std::string_view last) {
        if (token == "(" || token == "[" || token == "{") {
            open_.push_back(token == "(" && last == "func"        ? Open::after_func
                            : token == "{" && last == "interface" ? Open::interface
                                                                  : Open::other);
        } else if (token == ")" || token == "]" || token == "}") {
            shut_ = open_.empty() ? Open::other : open_.back();
            if (!open_.empty()) {
                open_.pop_back();
            }
        }
    }

    /// Whether a `new` behind `last` is a method's name: `func (p *Pool) new(size int)`,
    /// `interface { new(ctx Context) }`.
    bool declares_a_method(std::string_view last) const {
        return (last == ")" && shut_ == Open::after_func) ||
               (!open_.empty() && open_.back() == Open::interface);
    }

    char look(std::size_t at) const { return at < text_.size() ? text_[at] : '\0'; }

    /// Where the next code at or after `at` is: past blanks and comments.
    std::size_t code(std::size_t at) const {
        for (;;) {
            at = std::min(text_.find_first_not_of(" \t\r\n", at), text_.size());
            const auto two = text_.substr(at, 2);
            if (two == "//") {
                at = std::min(text_.find('\n', at), text_.size());
            } else if (two == "/*") {
                const auto end = text_.find("*/", at + 2);
                at = end == std::string_view::npos ? text_.size() : end + 2;
            } else {
                return at;
            }
        }
    }

    /// Where the word, the string or the character at `at` ends.
    std::size_t token_end(std::size_t at) const {
        const char c = text_[at];
        if (word_byte(c)) {
            while (word_byte(look(at))) {
                ++at;
            }
            return at;
        }
        ++at;
        if (c == '`') {
            const auto end = text_.find('`', at);
            return end == std::string_view::npos ? text_.size() : end + 1;
        }
        if (c == '"' || c == '\'') {
            while (at < text_.size() && text_[at] != c && text_[at] != '\n') {
                at += text_[at] == '\\' ? 2U : 1U;
            }
            return std::min(at + 1, text_.size());
        }
        return at;
    }

    /// Past the bracket that closes the `[` at `at`. All are paired in one walk, by the first to
    /// ask: `new(a[new(a[...` asks of each.
    std::size_t closed(std::size_t at) {
        if (pairs_.empty()) {
            std::vector<std::size_t> open; // in `pairs_`
            for (auto i = code(0); i < text_.size(); i = code(token_end(i))) {
                if (text_[i] == '[') {
                    open.push_back(pairs_.size());
                    pairs_.emplace_back(i, text_.size());
                } else if (text_[i] == ']' && !open.empty()) {
                    pairs_[open.back()].second = i + 1;
                    open.pop_back();
                }
            }
        }
        const auto pair =
            std::ranges::lower_bound(pairs_, at, {}, &std::pair<std::size_t, std::size_t>::first);
        return pair == pairs_.end() ? text_.size() : pair->second;
    }

    /// `(5)`, `(a.b())`, `(-x)`, `(T{})`, `(x + 1)` after the `new` that ends at `at`.
    bool gives_a_value(std::size_t at) {
        at = code(at);
        if (look(at) != '(') {
            return false;
        }
        at = code(at + 1);
        if (digit(look(at)) ||
            std::string_view("\"`'!-+^&").find(look(at)) != std::string_view::npos) {
            return at < text_.size();
        }
        while (look(at) == '*') {
            at = code(at + 1); // `*T`, or what `p` points to
        }
        if (!word_byte(look(at))) {
            return false; // `[]T`, `(T)`, nothing
        }
        // A path of names, and what may be the arguments of a generic type.
        for (;;) {
            const auto end = token_end(at);
            const auto word = text_.substr(at, end - at);
            constexpr std::array<std::string_view, 5> types{"chan", "func", "interface", "map",
                                                            "struct"};
            if (std::ranges::find(types, word) != types.end()) {
                return false;
            }
            if (word == "true" || word == "false") {
                return true;
            }
            at = code(end);
            if (look(at) != '.' || !word_byte(look(code(at + 1)))) {
                break;
            }
            at = code(at + 1);
        }
        if (look(at) == '[') {
            at = code(closed(at));
        }
        return at < text_.size() && look(at) != ')' && look(at) != ',';
    }

    std::string_view text_;
    std::vector<Open> open_;                                 // the brackets around
    Open shut_ = Open::other;                                // the one that was shut last
    std::vector<std::pair<std::size_t, std::size_t>> pairs_; // `[`, and past its `]`
};

} // namespace

std::vector<MacroSpan> go_new_of_values(std::string_view source) {
    return source.find("new") == std::string_view::npos ? std::vector<MacroSpan>{}
                                                        : Scan(source).run();
}

} // namespace ulsp::analysis::parse
