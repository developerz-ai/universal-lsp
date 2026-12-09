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
        std::string_view{"return"},   std::string_view{"new"},    std::string_view{"else"},
        std::string_view{"case"},     std::string_view{"func"},   std::string_view{"type"},
        std::string_view{"const"},    std::string_view{"range"},  std::string_view{"chan"},
        std::string_view{"map"},      std::string_view{"struct"}, std::string_view{"package"},
        std::string_view{"interface"}};
    for (const auto w : kWords) {
        if (w == word) {
            return true;
        }
    }
    return false;
}

// A type by the naming rule of every language whose shapes require one:
// capitalized, with a lowercase letter somewhere (`ENV`, `MAX` are constants).
bool type_like(std::string_view name) {
    return !name.empty() && name.front() >= 'A' && name.front() <= 'Z' &&
           std::ranges::any_of(name, [](char c) { return c >= 'a' && c <= 'z'; });
}

// Start of the member access (`.`, `?.`, `->`, `::`) that ends just before
// `at`, or `at` itself when there is none.
std::uint32_t access_before(std::string_view s, std::uint32_t at, MemberSyntax syntax) {
    const auto i = skip_back(s, at, space);
    if (i >= 2 && ((s[i - 2] == '?' && s[i - 1] == '.') || (s[i - 2] == ':' && s[i - 1] == ':') ||
                   (syntax.arrow && s[i - 2] == '-' && s[i - 1] == '>'))) {
        return i - 2;
    }
    if (i >= 1 && s[i - 1] == '.' && (i < 2 || s[i - 2] != '.')) {
        return i - 1;
    }
    return at;
}

bool self_word(std::string_view w) {
    return w == "this" || w == "self" || w == "$this" || w == "@";
}

bool capitalized(std::string_view w) {
    return !w.empty() && w.front() >= 'A' && w.front() <= 'Z';
}

// `name` starting at `begin` is the receiver; when it is itself a member
// (`a.b.m`), the whole chain is: `b` alone may be a different variable's
// spelling. Kept as the last name: a member of self (`this.repo.m`, the
// field's binding). A chain of capitalized names (`Geo.Circle.m`) is a module
// or nested type path, looked up whole. Any other chain of names is returned
// whole (`data.aws_ami.m`), so the resolver can tell it from a local; a chain
// through an expression (`f().b.m`) is `?`.
Receiver chained(std::string_view s, std::uint32_t begin, std::string_view name, bool path,
                 MemberSyntax syntax) {
    auto access = access_before(s, begin, syntax);
    if (access == begin) {
        return {.text = name, .path = path};
    }
    auto owner = ident_ending_at(s, skip_back(s, access, space));
    if (self_word(owner)) {
        return {.text = name, .path = path};
    }
    const auto end = static_cast<std::uint32_t>(begin + name.size());
    bool all_capitalized = capitalized(name);
    for (;;) {
        if (owner.empty()) {
            return {.text = "?", .path = path};
        }
        all_capitalized = all_capitalized && capitalized(owner) && s[access] == '.';
        const auto first = static_cast<std::uint32_t>(owner.data() - s.data());
        access = access_before(s, first, syntax);
        if (access == first) {
            const auto text = s.substr(first, end - first);
            if (std::ranges::any_of(text, [](char c) { return space(c); })) {
                return {.text = "?", .path = path};
            }
            return {.text = text, .path = path || all_capitalized};
        }
        owner = ident_ending_at(s, skip_back(s, access, space));
    }
}

// Past the type arguments opening at `at` (`<string, () => T[]>`, `<>`), on
// one line; `at` itself when they do not close there (a comparison).
std::uint32_t past_type_arguments(std::string_view source, std::uint32_t at) {
    int depth = 0;
    for (auto k = at; k < source.size() && k < at + kReach && source[k] != '\n'; ++k) {
        if (const char q = source[k]; q == '"' || q == '\'' || q == '`') {
            // A string literal type (`Set<"<">`): its brackets are text.
            const auto close = source.find(q, k + 1);
            if (close == std::string_view::npos || close >= at + kReach) {
                return at;
            }
            k = static_cast<std::uint32_t>(close);
        } else if (source[k] == '<') {
            ++depth;
        } else if (source[k] == '>' && source[k - 1] != '=' && --depth == 0) {
            return k + 1;
        }
    }
    return at;
}

} // namespace

Receiver receiver_before(std::string_view source, std::uint32_t at, MemberSyntax syntax) {
    if (at > source.size()) {
        return {};
    }
    auto i = skip_back(source, at, space);
    const bool path = i >= 2 && source[i - 2] == ':' && source[i - 1] == ':';
    if (i >= 2 && (path || (syntax.arrow && source[i - 2] == '-' && source[i - 1] == '>') ||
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
                return {.text = type, .path = path};
            }
        }
        return {.text = "?", .path = path};
    }
    const auto name = ident_ending_at(source, i);
    if (name.empty()) {
        return {.text = "?", .path = path};
    }
    return chained(source, static_cast<std::uint32_t>(name.data() - source.data()), name, path,
                   syntax);
}

std::string_view constructed_type_after(std::string_view source, std::uint32_t end,
                                        ConstructionSyntax syntax) {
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
    const bool via_new =
        source.substr(i).starts_with("new") && i + 3 < source.size() && space(source[i + 3]);
    if (via_new) {
        i = skip_fwd(source, i + 3, inline_space);
    }
    if (i < source.size() && source[i] == '&') {
        i = skip_fwd(source, i + 1, inline_space);
    }
    const auto type = ident_starting_at(source, i);
    if (type.empty() || is_keyword(type)) {
        return {};
    }
    i += static_cast<std::uint32_t>(type.size());
    const auto at = [source](std::uint32_t k) { return k < source.size() ? source[k] : '\0'; };
    if (via_new) {
        i = at(i) == '<' ? past_type_arguments(source, i) : i; // `new Map<K, V>(`
        return at(i) == '(' || at(i) == '{' ? type : std::string_view{};
    }
    if (syntax.new_method) {
        // `Foo.new`, `Foo::new(`, `Foo:new(`, through a path of types only
        // (`Shapes::Circle.new`): a value or module in the chain is not a type.
        auto last = type;
        auto j = i;
        while (type_like(last) && at(j) == ':' && at(j + 1) == ':') {
            const auto seg = ident_starting_at(source, j + 2);
            if (seg == "new" || !type_like(seg)) {
                break;
            }
            last = seg;
            j += 2 + static_cast<std::uint32_t>(seg.size());
        }
        const auto method = j;
        if (at(j) == ':' && at(j + 1) == ':') {
            j += 2;
        } else if (at(j) == '.' || at(j) == ':') {
            j += 1;
        }
        if (type_like(last) && j != method && ident_starting_at(source, j) == "new") {
            return last;
        }
    }
    if (syntax.literal && (syntax.any_case_literal || type_like(type)) &&
        at(skip_fwd(source, i, inline_space)) == '{') {
        return type;
    }
    if (syntax.type_call && type_like(type) && at(i) == '(') {
        return type;
    }
    return {};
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
    const auto name = ident_ending_at(source, i);
    const auto before =
        skip_back(source, i - static_cast<std::uint32_t>(name.size()), inline_space);
    if (before > 0 && source[before - 1] == ':' && (before < 2 || source[before - 2] != ':')) {
        return {}; // `x: Base = ...`: `Base` is the annotation, not the name
    }
    return name;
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
