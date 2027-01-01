#include "index/attribute_names.hpp"

namespace ulsp::indexer {
namespace {

/// Where the comment begins that `text` ends with, by its `*/`; npos for none.
std::size_t comment_at(std::string_view text) {
    constexpr std::size_t shortest = 4; // `/**/`
    if (text.size() < shortest) {
        return std::string_view::npos;
    }
    auto at = text.rfind('/', text.size() - shortest);
    while (at != std::string_view::npos && text[at + 1] != '*') {
        at = at == 0 ? std::string_view::npos : text.rfind('/', at - 1);
    }
    return at;
}

/// `text` without the blanks and comments of C# that it ends with.
std::string_view code_of(std::string_view text) {
    while (true) {
        const auto end = text.find_last_not_of(" \t\r\n") + 1; // npos + 1 is 0
        const bool line_ended = text.find('\n', end) != std::string_view::npos;
        text = text.substr(0, end);
        const auto line = text.rfind('\n') + 1;
        const auto comment = text.ends_with("*/") ? comment_at(text)
                             : line_ended         ? text.find("//", line)
                                                  : std::string_view::npos;
        if (comment == std::string_view::npos) {
            return text;
        }
        text = text.substr(0, comment);
    }
}

} // namespace

bool behind_a_dot(std::string_view text, std::string_view owner, std::string_view word) {
    for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
        const auto before = code_of(text.substr(0, at));
        if (before.ends_with('.') &&
            code_of(before.substr(0, before.size() - 1)).ends_with(owner)) {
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
