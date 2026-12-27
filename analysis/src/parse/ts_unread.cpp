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

/// Past the comment or the string that begins at `at`; `at` where none does.
std::size_t past_quoted(std::string_view text, std::size_t at) {
    const auto past = [&](std::string_view end, std::size_t from) {
        const auto found = text.find(end, from);
        return found == std::string_view::npos ? text.size() : found + end.size();
    };
    const auto rest = text.substr(at);
    if (rest.starts_with("//")) {
        return past("\n", at);
    }
    if (rest.starts_with("/*")) {
        return past("*/", at + 2);
    }
    if (rest.empty() || std::string_view("'\"`").find(rest.front()) == std::string_view::npos) {
        return at;
    }
    auto end = at + 1;
    while (end < text.size() && text[end] != text[at]) {
        end += text[end] == '\\' ? 2U : 1U;
    }
    return std::min(end + 1, text.size());
}

/// Past the bracket that closes the one at `at`, or npos. `steps` is what the scan may still read
/// of the file: a text of nothing but open brackets is not read once for each.
std::size_t past_closing(std::string_view text, std::size_t at, char close, std::size_t& steps) {
    const char open = text[at];
    std::size_t depth = 0;
    while (at < text.size() && steps > 0) {
        if (const auto past = past_quoted(text, at); past != at) {
            steps -= std::min(steps, past - at);
            at = past;
            continue;
        }
        const bool arrow = close == '>' && at > 0 && text[at - 1] == '=';
        depth += text[at] == open ? 1U : 0U;
        depth -= text[at] == close && !arrow ? 1U : 0U;
        ++at;
        --steps;
        if (depth == 0) {
            return at;
        }
    }
    return std::string_view::npos;
}

/// Whether `<` at `at` opens the parameters of a signature: `<T>(x: T): R`, and no JSX tag.
bool opens_signature(std::string_view text, std::size_t at, std::size_t& steps) {
    const auto name = after_blanks(text, at + 1);
    const auto end = word_end(text, name);
    const auto next = text.substr(after_blanks(text, end));
    const bool lists = next.starts_with(',') || next.starts_with('>') || next.starts_with('=') ||
                       next.starts_with("extends") || text.substr(name, end - name) == "const";
    if (end == name || !lists) {
        return false; // `<div className="wide">`
    }
    const auto closed = past_closing(text, at, '>', steps);
    const auto parameters =
        closed == std::string_view::npos ? text.size() : after_blanks(text, closed);
    if (parameters == text.size() || text[parameters] != '(') {
        return false;
    }
    const auto behind = past_closing(text, parameters, ')', steps);
    return behind != std::string_view::npos &&
           text.substr(after_blanks(text, behind)).starts_with(':');
}

/// Where the comment begins that ends with the `/` at `last`, or npos. `steps` as above.
std::size_t comment_start(std::string_view text, std::size_t last, std::size_t& steps) {
    for (auto at = last; at >= 3 && steps > 0; --at, --steps) {
        if (text[at - 3] == '/' && text[at - 2] == '*') {
            return at - 3;
        }
    }
    return std::string_view::npos;
}

/// The last byte of code before `at`, comments aside, or npos. `steps` as in past_closing.
std::size_t code_before(std::string_view text, std::size_t at, std::size_t& steps) {
    while (at > 0) {
        const auto last = text.find_last_not_of(" \t\r\n", at - 1);
        if (last == std::string_view::npos) {
            return last;
        }
        if (last > 0 && text[last] == '/' && text[last - 1] == '*') {
            const auto open = comment_start(text, last, steps);
            if (open == std::string_view::npos) {
                return last;
            }
            at = open;
            continue;
        }
        const auto line = text.rfind('\n', last) + 1; // npos + 1 is 0
        auto code = line;
        while (code <= last && !text.substr(code).starts_with("//")) {
            code = std::max(past_quoted(text, code), code + 1);
        }
        if (code > last) {
            return last;
        }
        at = code; // `foo(): void // why`
    }
    return std::string_view::npos;
}

/// Whether the member of a type can end with the byte at `at`: not in `(a) =>`, `x =`, `A |`.
bool ends_member(std::string_view text, std::size_t at) {
    const char c = text[at];
    return word_byte(c) || std::string_view(")]}'\"`").find(c) != std::string_view::npos ||
           (c == '>' && (at == 0 || text[at - 1] != '='));
}

} // namespace

std::vector<MacroSpan> ts_generic_signatures(std::string_view source) {
    std::vector<MacroSpan> out;
    auto steps = 4 * source.size();
    for (auto at = source.find('<'); at != std::string_view::npos; at = source.find('<', at + 1)) {
        const auto indent = before_blanks(source, at);
        if (indent == at || indent == 0 || source[indent - 1] != '\n' ||
            !opens_signature(source, at, steps)) {
            continue;
        }
        const auto before = code_before(source, indent, steps);
        if (before != std::string_view::npos && ends_member(source, before)) {
            out.push_back({.begin = static_cast<std::uint32_t>(at - 1),
                           .end = static_cast<std::uint32_t>(at),
                           .kind = MacroSpan::Kind::semicolon});
        }
    }
    return out;
}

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
    for (const auto& more : {ts_import_arrays(source), ts_generic_signatures(source)}) {
        out.insert(out.end(), more.begin(), more.end());
    }
    std::ranges::sort(out, {}, &MacroSpan::begin);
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
