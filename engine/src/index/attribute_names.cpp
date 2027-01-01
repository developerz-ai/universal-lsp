#include "index/attribute_names.hpp"

namespace ulsp::indexer {
namespace {

/// Where the comment begins that `text` ends with, by its `*/`: none has another in it, so it is
/// the first `/*` after the comment before. npos for none.
std::size_t comment_at(std::string_view text) {
    constexpr std::size_t shortest = 4; // `/**/`
    auto begin = std::string_view::npos;
    if (text.size() < shortest) {
        return begin;
    }
    for (auto at = text.rfind('/', text.size() - shortest); at != std::string_view::npos;
         at = text.rfind('/', at - 1)) {
        if (text[at + 1] == '*') {
            begin = at;
        } else if (at > 0 && text[at - 1] == '*') {
            break;
        }
        if (at == 0) {
            break;
        }
    }
    return begin;
}

/// `text` without the blanks and comments of C# that it ends with.
std::string_view code_of(std::string_view text) {
    while (true) {
        const auto end = text.find_last_not_of(" \t\r\n") + 1; // npos + 1 is 0
        const bool line_ended = text.find('\n', end) != std::string_view::npos;
        text = text.substr(0, end);
        auto comment = std::string_view::npos;
        if (text.ends_with("*/")) {
            comment = comment_at(text);
        } else if (line_ended) { // once a line: of a long one each name would read all before it
            comment = text.find("//", text.rfind('\n') + 1);
        }
        if (comment == std::string_view::npos) {
            return text;
        }
        text = text.substr(0, comment);
    }
}

/// Takes `word` off the end of `text`; false where that ends with something else.
bool take(std::string_view& text, std::string_view word) {
    text = code_of(text);
    if (!text.ends_with(word)) {
        return false;
    }
    text.remove_suffix(word.size());
    return true;
}

} // namespace

bool behind_a_dot(std::string_view text, std::string_view owner, std::string_view word) {
    for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
        auto before = text.substr(0, at);
        auto rest = owner; // `A.B`, and `A . B` is the same
        bool is = true;
        while (is && !rest.empty()) {
            const auto dot = rest.rfind('.') + 1; // npos + 1 is 0
            is = take(before, ".") && take(before, rest.substr(dot));
            rest = rest.substr(0, dot == 0 ? 0 : dot - 1);
        }
        if (is) {
            return true;
        }
    }
    return false;
}

bool takes_types(std::string_view text, std::string_view word) {
    for (auto at = text.find('<'); at != std::string_view::npos; at = text.find('<', at + 1)) {
        const auto before = code_of(text.substr(0, at));
        if (before.ends_with(word) || before.ends_with(std::string(word) + "Attribute")) {
            return true;
        }
    }
    return false;
}

std::string attribute_name(std::string_view written) {
    std::string out;
    while (true) {
        written = code_of(written);
        if (written.empty()) {
            return out;
        }
        out.insert(out.begin(), written.back());
        written.remove_suffix(1);
    }
}

} // namespace ulsp::indexer
