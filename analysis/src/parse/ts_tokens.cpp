#include "ts_tokens.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

constexpr std::array<std::string_view, 15> kBefore{
    "return", "typeof", "case", "in", "of",  "delete",     "void",   "throw",
    "await",  "yield",  "else", "do", "new", "instanceof", "default"};
/// The bracket behind them holds a condition, no value.
constexpr std::array<std::string_view, 4> kHeads{"if", "while", "for", "with"};

template <std::size_t N>
bool has(const std::array<std::string_view, N>& words, std::string_view word) {
    return std::ranges::find(words, word) != words.end();
}

} // namespace

std::size_t word_end(std::string_view text, std::size_t at) {
    while (at < text.size() && word_byte(text[at])) {
        ++at;
    }
    return at;
}

std::size_t past_string(std::string_view text, std::size_t at) {
    const char quote = text[at];
    for (++at; at < text.size() && text[at] != '\n'; ++at) {
        if (text[at] == quote) {
            return at + 1;
        }
        at += text[at] == '\\' ? 1U : 0U;
    }
    return std::min(at, text.size());
}

std::size_t past_comment(std::string_view text, std::size_t at) {
    const auto opened = text.substr(at, 2);
    if (opened == "//") {
        return std::min(text.find('\n', at), text.size());
    }
    if (opened != "/*") {
        return at;
    }
    const auto end = text.find("*/", at + 2);
    return end == kNowhere ? end : end + 2;
}

std::size_t past_expression(std::string_view text, std::size_t at) {
    constexpr std::size_t most = 1024;
    text = text.substr(0, at + most);
    bool listed = false; // in `[/]`
    for (auto end = at + 1; end < text.size() && text[end] != '\n'; ++end) {
        const char c = text[end];
        if (c == '/' && !listed) {
            return end + 1;
        }
        listed = c == '[' || (listed && c != ']');
        end += c == '\\' ? 1U : 0U;
    }
    return at + 1;
}

bool Behind::wants_value() const {
    return word_.empty() ? wants_ : has(kBefore, word_);
}

void Behind::took(std::string_view text, std::size_t begin, std::size_t end) {
    const char c = text[begin];
    const char by = begin > 0 ? text[begin - 1] : '\0';
    // `width! / 2`, and `return!/a/.test(b)`
    const bool prefix = c == '!' && (wants_value() || (!word_byte(by) && !one_of(")]", by)));
    const bool member = std::exchange(member_, c == '.' && by != '.'); // `...` takes a value
    const auto word = std::exchange(word_, {});
    wants_ = false;
    if (word_byte(c)) {
        if (!member) { // `box.return / 2`
            word_ = text.substr(begin, end - begin);
        }
    } else if (c == '(') {
        open_.push_back(has(kHeads, word));
        wants_ = true;
    } else if (c == ')' && !open_.empty()) { // `if (ok) /a/.test(b)`, and `(a + b) / 2`
        wants_ = open_.back();
        open_.pop_back();
    } else if (one_of("+-", c)) { // `i++ / 2`
        wants_ = by != c;
    } else {
        wants_ = prefix || one_of(",=:[&|?{;*%~^", c) || (c == '>' && by == '=') ||
                 (c == '.' && by == c);
    }
}

std::size_t past_template(std::string_view text, std::size_t at) {
    std::vector<std::size_t> code; // of each `${` around, the braces that are open in it
    bool written = true;           // in the text of a template, not in the code of a `${`
    Behind behind;                 // in that code
    for (++at; at < text.size();) {
        const char c = text[at];
        if (written) {
            if (c == '`' && code.empty()) {
                return at + 1;
            }
            const bool opens = text.substr(at, 2) == "${";
            if (opens) {
                code.push_back(0);
                behind = {};
            } else if (c == '`') {
                behind.took_template();
            }
            written = c != '`' && !opens;
            at += opens || c == '\\' ? 2U : 1U;
            continue;
        }
        const auto comment = past_comment(text, at);
        if (comment != at || one_of(" \t\r\n", c)) {
            if (comment == kNowhere) {
                break;
            }
            at = std::max(comment, at + 1);
            continue;
        }
        const auto begin = at;
        at = word_byte(c)                       ? word_end(text, at)
             : one_of("'\"", c)                 ? past_string(text, at)
             : c == '/' && behind.wants_value() ? past_expression(text, at)
                                                : at + 1;
        behind.took(text, begin, at);
        if (c == '`') {
            written = true;
        } else if (c == '{') {
            ++code.back();
        } else if (c == '}' && code.back() > 0) {
            --code.back();
        } else if (c == '}') {
            code.pop_back();
            written = true;
        }
    }
    return kNowhere;
}

} // namespace ulsp::analysis::parse
