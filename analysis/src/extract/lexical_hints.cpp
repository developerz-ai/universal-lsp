#include "lexical_hints.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::extract::detail {
namespace {

// Bound on how far a hint looks: hints are about adjacent tokens, and an
// unbounded scan over a minified line would be quadratic in the line length.
constexpr std::uint32_t kReach = 96;

bool ident(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || c == '_' ||
           c == '$' || u >= 0x80;
}

bool space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

bool inline_space(char c) {
    return c == ' ' || c == '\t';
}

std::uint32_t skip_back(std::string_view s, std::uint32_t i, bool (*pred)(char)) {
    const std::uint32_t floor = i > kReach ? i - kReach : 0;
    while (i > floor && pred(s[i - 1])) {
        --i;
    }
    return i;
}

std::uint32_t skip_fwd(std::string_view s, std::uint32_t i, bool (*pred)(char)) {
    const auto limit = static_cast<std::uint32_t>(std::min<std::size_t>(s.size(), i + kReach));
    while (i < limit && pred(s[i])) {
        ++i;
    }
    return i;
}

// Identifier ending at `end`, `@`/`@@` sigils included (Ruby instance variables).
std::string_view ident_ending_at(std::string_view s, std::uint32_t end) {
    auto i = skip_back(s, end, ident);
    while (i > 0 && s[i - 1] == '@') {
        --i;
    }
    const auto text = s.substr(i, end - i);
    return text.empty() || (text.front() >= '0' && text.front() <= '9') ? std::string_view{} : text;
}

std::string_view ident_starting_at(std::string_view s, std::uint32_t begin) {
    const auto end = skip_fwd(s, begin, ident);
    const auto text = s.substr(begin, end - begin);
    return text.empty() || (text.front() >= '0' && text.front() <= '9') ? std::string_view{} : text;
}

bool is_keyword(std::string_view word) {
    constexpr std::array kWords{
        std::string_view{"return"}, std::string_view{"new"},    std::string_view{"else"},
        std::string_view{"case"},   std::string_view{"func"},   std::string_view{"type"},
        std::string_view{"const"},  std::string_view{"range"},  std::string_view{"chan"},
        std::string_view{"map"},    std::string_view{"struct"}, std::string_view{"package"}};
    for (const auto w : kWords) {
        if (w == word) {
            return true;
        }
    }
    return false;
}

} // namespace

std::string_view receiver_before(std::string_view source, std::uint32_t at, MemberSyntax syntax) {
    if (at > source.size()) {
        return {};
    }
    auto i = skip_back(source, at, space);
    if (i >= 2 && ((syntax.arrow && source[i - 2] == '-' && source[i - 1] == '>') ||
                   (source[i - 2] == ':' && source[i - 1] == ':') ||
                   (source[i - 2] == '?' && source[i - 1] == '.'))) {
        i -= 2;
    } else if ((i >= 1 && source[i - 1] == '.' && (i < 2 || source[i - 2] != '.')) ||
               (syntax.colon && i >= 1 && i == at && source[i - 1] == ':' &&
                (i < 2 || source[i - 2] != ':'))) {
        i -= 1;
    } else {
        return {};
    }
    i = skip_back(source, i, space);
    if (i == 0) {
        return {};
    }
    if (source[i - 1] == ')') {
        // `new Foo(...).m`: the receiver is a fresh Foo.
        int depth = 0;
        const std::uint32_t floor = i > kReach ? i - kReach : 0;
        auto j = i;
        while (j > floor) {
            --j;
            depth += source[j] == ')' ? 1 : source[j] == '(' ? -1 : 0;
            if (depth == 0) {
                break;
            }
        }
        if (depth == 0) {
            const auto type = ident_ending_at(source, skip_back(source, j, inline_space));
            const auto before =
                skip_back(source, j - static_cast<std::uint32_t>(type.size()), inline_space);
            if (!type.empty() && before >= 3 && source.substr(before - 3, 3) == "new") {
                return type;
            }
        }
        return "?";
    }
    const auto name = ident_ending_at(source, i);
    return name.empty() ? std::string_view{"?"} : name;
}

std::string_view constructed_type_after(std::string_view source, std::uint32_t end) {
    auto i = skip_fwd(source, end, inline_space);
    if (i < source.size() && source[i] == ':' && (i + 1 >= source.size() || source[i + 1] != '=')) {
        // An annotation before the initializer (`x: Foo = ...`): skip to the `=`.
        while (i < source.size() && i < end + kReach && source[i] != '=' && source[i] != '\n') {
            ++i;
        }
    } else if (i + 1 < source.size() && source[i] == ':' && source[i + 1] == '=') {
        ++i;
    }
    if (i >= source.size() || source[i] != '=' ||
        (i + 1 < source.size() && (source[i + 1] == '=' || source[i + 1] == '>'))) {
        return {};
    }
    i = skip_fwd(source, i + 1, inline_space);
    if (source.substr(i).starts_with("new") && i + 3 < source.size() && space(source[i + 3])) {
        i = skip_fwd(source, i + 3, inline_space);
    }
    if (i < source.size() && source[i] == '&') {
        i = skip_fwd(source, i + 1, inline_space);
    }
    std::string_view last;
    std::string_view previous;
    while (true) {
        const auto seg = ident_starting_at(source, i);
        if (seg.empty()) {
            break;
        }
        previous = last;
        last = seg;
        i += static_cast<std::uint32_t>(seg.size());
        if (i + 1 < source.size() && source[i] == ':' && source[i + 1] == ':') {
            i += 2;
        } else if (i < source.size() && source[i] == '.') {
            i += 1;
        } else {
            break;
        }
    }
    if (last.empty()) {
        return {};
    }
    if (last == "new" && !previous.empty()) {
        return previous; // Ruby `Foo.new`, Rust `Foo::new(`
    }
    const bool opens = i < source.size() && (source[i] == '(' || source[i] == '{');
    return opens ? last : std::string_view{};
}

std::string_view assigned_name_before(std::string_view source, std::uint32_t at) {
    if (at > source.size()) {
        return {};
    }
    auto i = skip_back(source, at, inline_space);
    if (i >= 1 && source[i - 1] == '&') {
        i = skip_back(source, i - 1, inline_space);
    }
    if (i >= 3 && source.substr(i - 3, 3) == "new" && (i == 3 || !ident(source[i - 4]))) {
        i = skip_back(source, i - 3, inline_space);
    }
    if (i == 0 || source[i - 1] != '=') {
        return {};
    }
    --i;
    if (i > 0 && source[i - 1] == ':') {
        --i; // Go `:=`
    } else if (i > 0 && (source[i - 1] == '=' || source[i - 1] == '!' || source[i - 1] == '<' ||
                         source[i - 1] == '>' || source[i - 1] == '+' || source[i - 1] == '-' ||
                         source[i - 1] == '*' || source[i - 1] == '/')) {
        return {};
    }
    i = skip_back(source, i, inline_space);
    return ident_ending_at(source, i);
}

std::string_view assigned_ident_after(std::string_view source, std::uint32_t end) {
    auto i = skip_fwd(source, end, inline_space);
    if (i >= source.size() || source[i] != '=' ||
        (i + 1 < source.size() && (source[i + 1] == '=' || source[i + 1] == '>'))) {
        return {};
    }
    i = skip_fwd(source, i + 1, inline_space);
    const auto name = ident_starting_at(source, i);
    i = skip_fwd(source, i + static_cast<std::uint32_t>(name.size()), inline_space);
    const bool ends = i >= source.size() || source[i] == '\n' || source[i] == '\r' ||
                      source[i] == ';' || source[i] == ',';
    return ends && !is_keyword(name) ? name : std::string_view{};
}

std::string_view annotated_name_before(std::string_view source, std::uint32_t at) {
    if (at > source.size()) {
        return {};
    }
    auto i = skip_back(source, at, inline_space);
    while (i > 0 && (source[i - 1] == '&' || source[i - 1] == '*')) {
        i = skip_back(source, i - 1, inline_space);
    }
    if (i >= 3 && source.substr(i - 3, 3) == "mut") {
        i = skip_back(source, i - 3, inline_space);
        while (i > 0 && source[i - 1] == '&') {
            i = skip_back(source, i - 1, inline_space);
        }
    }
    if (i == 0 || source[i - 1] != ':' || (i >= 2 && source[i - 2] == ':')) {
        return {};
    }
    i = skip_back(source, i - 1, inline_space);
    if (i > 0 && source[i - 1] == '?') {
        --i;
    }
    return ident_ending_at(source, i);
}

std::string_view declared_name_after(std::string_view source, std::uint32_t end) {
    auto i = end;
    if (i < source.size() && source[i] == '<') {
        int depth = 0;
        for (; i < source.size() && i < end + kReach; ++i) {
            depth += source[i] == '<' ? 1 : source[i] == '>' ? -1 : 0;
            if (depth == 0) {
                ++i;
                break;
            }
        }
    }
    i = skip_fwd(source, i, inline_space);
    while (i < source.size() && (source[i] == '*' || source[i] == '&')) {
        i = skip_fwd(source, i + 1, inline_space);
    }
    if (i == end) {
        return {}; // `Foo` directly followed by something: no declarator
    }
    const auto name = ident_starting_at(source, i);
    if (name.empty() || is_keyword(name)) {
        return {};
    }
    i = skip_fwd(source, i + static_cast<std::uint32_t>(name.size()), inline_space);
    if (i >= source.size()) {
        return {};
    }
    const char next = source[i];
    return next == ',' || next == ';' || next == ')' || next == '=' || next == '[' || next == ':'
               ? name
               : std::string_view{};
}

std::string_view go_declared_name_before(std::string_view source, std::uint32_t at) {
    if (at > source.size()) {
        return {};
    }
    auto i = at;
    while (i > 0 && source[i - 1] == '*') {
        --i;
    }
    if (i == 0 || !inline_space(source[i - 1])) {
        return {}; // `name Type` needs the space between the two
    }
    i = skip_back(source, i, inline_space);
    const auto name = ident_ending_at(source, i);
    if (name.empty() || is_keyword(name)) {
        return {};
    }
    auto j = skip_back(source, i - static_cast<std::uint32_t>(name.size()), inline_space);
    if (j == 0 || source[j - 1] == '(' || source[j - 1] == ',' || source[j - 1] == '\n' ||
        source[j - 1] == '{') {
        return name;
    }
    return ident_ending_at(source, j) == "var" ? name : std::string_view{};
}

} // namespace ulsp::analysis::extract::detail
