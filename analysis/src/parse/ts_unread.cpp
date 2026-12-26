#include "analysis/parse/ts_unread.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>

namespace ulsp::analysis::parse {
namespace {

constexpr std::string_view kUsing = "using";
constexpr std::string_view kAwait = "await";

bool word_byte(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           c == '$' || static_cast<unsigned char>(c) >= 0x80U;
}

/// Where the word at `at` ends; `at` for none.
std::size_t word_end(std::string_view text, std::size_t at) {
    while (at < text.size() && word_byte(text[at])) {
        ++at;
    }
    return at;
}

/// Past the blanks before `at`, on its line.
std::size_t before_blanks(std::string_view text, std::size_t at) {
    while (at > 0 && (text[at - 1] == ' ' || text[at - 1] == '\t')) {
        --at;
    }
    return at;
}

/// Whether a statement can start at `at`, or the head of a `for`: a line does, or what stands
/// before it on its line ends one or opens a block.
bool starts_there(std::string_view text, std::size_t at) {
    const auto end = before_blanks(text, at);
    return end == 0 || std::string_view("\n\r;:{}()").find(text[end - 1]) != std::string_view::npos;
}

/// ` file = open()`, ` file: File = open()`, ` file of files` behind the word that ends at `at`.
bool declares(std::string_view text, std::size_t at) {
    const auto name = text.find_first_not_of(" \t", at);
    if (name == std::string_view::npos || name == at || (text[name] >= '0' && text[name] <= '9')) {
        return false;
    }
    const auto end = word_end(text, name);
    const auto after = text.find_first_not_of(" \t\r\n", end);
    if (end == name || after == std::string_view::npos) {
        return false;
    }
    const auto rest = text.substr(after);
    return rest.starts_with(':') || (rest.starts_with("of") && word_end(rest, 0) == 2) ||
           (rest.starts_with('=') && !rest.starts_with("==") && !rest.starts_with("=>"));
}

/// Past the blanks at `at`.
std::size_t after_blanks(std::string_view text, std::size_t at) {
    return std::min(text.find_first_not_of(" \t\r\n", at), text.size());
}

/// Past `("./a").B.Item` at `at`, just behind an `import`; none for anything else.
std::optional<std::size_t> after_import_type(std::string_view text, std::size_t at) {
    if (at >= text.size() || text[at] != '(') {
        return std::nullopt;
    }
    const auto open = after_blanks(text, at + 1);
    if (open == text.size() || (text[open] != '"' && text[open] != '\'')) {
        return std::nullopt;
    }
    const auto close = text.find_first_of("\"'\n", open + 1);
    if (close == std::string_view::npos || text[close] != text[open]) {
        return std::nullopt;
    }
    auto end = after_blanks(text, close + 1);
    if (end == text.size() || text[end] != ')') {
        return std::nullopt;
    }
    ++end;
    while (end < text.size() && text[end] == '.') {
        end = word_end(text, end + 1);
    }
    return end;
}

} // namespace

std::vector<MacroSpan> ts_import_arrays(std::string_view source) {
    constexpr std::string_view import = "import";
    std::vector<MacroSpan> out;
    for (auto at = source.find(import); at != std::string_view::npos;
         at = source.find(import, at + import.size())) {
        const auto type = after_import_type(source, at + import.size());
        if (!type || (at > 0 && word_byte(source[at - 1]))) {
            continue;
        }
        for (auto open = after_blanks(source, *type); source.substr(open).starts_with('[');) {
            const auto close = after_blanks(source, open + 1);
            if (!source.substr(close).starts_with(']')) {
                break; // `import("./a").Item["name"]`
            }
            for (const auto bracket : {open, close}) {
                out.push_back({.begin = static_cast<std::uint32_t>(bracket),
                               .end = static_cast<std::uint32_t>(bracket + 1),
                               .kind = MacroSpan::Kind::text});
            }
            open = after_blanks(source, close + 1);
        }
    }
    return out;
}

std::vector<MacroSpan> ts_unread(std::string_view source) {
    auto out = ts_using_declarations(source);
    const auto arrays = ts_import_arrays(source);
    const auto declared = static_cast<std::ptrdiff_t>(out.size());
    out.insert(out.end(), arrays.begin(), arrays.end());
    std::ranges::inplace_merge(out, out.begin() + declared, {}, &MacroSpan::begin);
    return out;
}

std::vector<MacroSpan> ts_using_declarations(std::string_view source) {
    std::vector<MacroSpan> out;
    const auto add = [&](std::size_t begin, std::string_view word, MacroSpan::Kind kind) {
        out.push_back({.begin = static_cast<std::uint32_t>(begin),
                       .end = static_cast<std::uint32_t>(begin + word.size()),
                       .kind = kind});
    };
    for (auto at = source.find(kUsing); at != std::string_view::npos;
         at = source.find(kUsing, at + kUsing.size())) {
        if ((at > 0 && word_byte(source[at - 1])) || !declares(source, at + kUsing.size())) {
            continue;
        }
        const auto before = before_blanks(source, at);
        const bool awaited = before < at && source.substr(0, before).ends_with(kAwait);
        if (!starts_there(source, awaited ? before - kAwait.size() : at)) {
            continue;
        }
        if (awaited) {
            add(before - kAwait.size(), kAwait, MacroSpan::Kind::text);
        }
        add(at, kUsing, MacroSpan::Kind::const_);
    }
    return out;
}

} // namespace ulsp::analysis::parse
