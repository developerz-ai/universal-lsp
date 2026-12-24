#include "lexical_hints.hpp"

#include "line_comments.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::extract::detail {
namespace {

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

// Start of the member access (`.`, `?.`, `->`, `?->`, `::`) that ends just
// before `from`, or `from` itself when there is none.
std::uint32_t access_before(std::string_view s, std::uint32_t from, MemberSyntax syntax,
                            TSNode root) {
    const auto at = before_comments(s, from, root);
    const auto i = skip_back(s, at, space);
    if (syntax.arrow && i >= 3 && s.substr(i - 3, 3) == "?->") {
        return i - 3; // PHP's nullsafe access
    }
    if (i >= 2 && ((s[i - 2] == '?' && s[i - 1] == '.') || (s[i - 2] == ':' && s[i - 1] == ':') ||
                   (syntax.arrow && s[i - 2] == '-' && s[i - 1] == '>'))) {
        return i - 2;
    }
    if (i >= 1 && s[i - 1] == '.' && (i < 2 || s[i - 2] != '.')) {
        return i - 1;
    }
    return from;
}

// `Acme\Shapes` in PHP's `Acme\Shapes\area`, `\Acme` in `\Acme\area`, `\` in
// `\area`: with the leading separator a name starts at the global namespace.
std::string_view namespace_before(std::string_view s, std::uint32_t at) {
    auto begin = at;
    while (begin >= 1 && s[begin - 1] == '\\') {
        const auto name = ident_ending_at(s, begin - 1);
        if (name.empty()) {
            return s.substr(begin - 1, std::max(at - begin, 1U));
        }
        begin = static_cast<std::uint32_t>(name.data() - s.data());
    }
    return begin == at ? std::string_view{} : s.substr(begin, at - 1 - begin);
}

bool self_word(std::string_view w) {
    return w == "this" || w == "self" || w == "$this" || w == "@";
}

/// Whether the C++ `::` at `at` follows nothing it could qualify: it starts at
/// the global namespace. After a space stands an operator or a keyword, or
/// else a name (`a ::f()`), of which nothing is said.
bool starts_global(std::string_view s, std::uint32_t at) {
    const auto before = skip_back_lines(s, at);
    if (comment_between(s, before, at)) {
        return false; // `ns /**/ ::f()`
    }
    const auto word = ident_ending_at(s, before);
    if (word.empty()) {
        return before == 0 || (s[before - 1] != '>' && s[before - 1] != ')');
    }
    constexpr std::array keywords{
        std::string_view{"return"},    std::string_view{"case"},     std::string_view{"else"},
        std::string_view{"do"},        std::string_view{"throw"},    std::string_view{"new"},
        std::string_view{"co_return"}, std::string_view{"co_await"}, std::string_view{"co_yield"}};
    return before < at && std::ranges::find(keywords, word) != keywords.end();
}

/// The name in front of the access at `access`; none when a comment may hide it.
std::string_view owner_before(std::string_view s, std::uint32_t access) {
    const auto before = skip_back_lines(s, access);
    return comment_between(s, before, access) ? std::string_view{} : ident_ending_at(s, before);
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
                 MemberSyntax syntax, TSNode root) {
    auto access = access_before(s, begin, syntax, root);
    if (access == begin) {
        return {.text = name, .path = path};
    }
    const auto end = static_cast<std::uint32_t>(begin + name.size());
    const auto global = [&] {
        return syntax.global && s[access] == ':' && starts_global(s, access);
    };
    if (path && global()) {
        return {.text = s.substr(access, end - access), .path = true};
    }
    auto owner = owner_before(s, access);
    if (self_word(owner)) {
        return {.text = name, .path = path};
    }
    bool all_capitalized = capitalized(name);
    for (;;) {
        // Or a chain longer than code has: each use would carry all before it.
        if (owner.empty() || owner.data() - s.data() + 8LL * kReach < end) {
            return {.text = "?", .path = path};
        }
        all_capitalized = all_capitalized && capitalized(owner) && s[access] == '.';
        const auto first = static_cast<std::uint32_t>(owner.data() - s.data());
        access = access_before(s, first, syntax, root);
        if (access == first) {
            const auto text = s.substr(first, end - first);
            if (std::ranges::any_of(text, [](char c) { return space(c); })) {
                return {.text = "?", .path = path};
            }
            return {.text = text, .path = path || all_capitalized};
        }
        if (path && global()) {
            return {.text = s.substr(access, end - access), .path = true};
        }
        owner = owner_before(s, access);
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

// Start of the type arguments closing just before `at` (`Repo<User>|()`), on
// one line; `at` itself when there are none.
std::uint32_t before_type_arguments(std::string_view source, std::uint32_t at) {
    const std::uint32_t floor = at > kReach ? at - kReach : 0;
    int depth = 0;
    for (auto k = at; k > floor && source[k - 1] != '\n'; --k) {
        const char c = source[k - 1];
        const bool arrow = k >= 2 && (source[k - 2] == '-' || source[k - 2] == '=');
        if (c == '>' && !arrow) {
            ++depth;
        } else if (c == '<' && --depth == 0) {
            return k - 1;
        }
        if (depth == 0) {
            break; // what precedes `at` is no `>`
        }
    }
    return at;
}

/// Past the `<...>` at `i`, when there is one.
std::uint32_t after_type_arguments(std::string_view source, std::uint32_t i) {
    if (i >= source.size() || source[i] != '<') {
        return i;
    }
    int depth = 0;
    for (const auto from = i; i < source.size() && i < from + kReach; ++i) {
        depth += source[i] == '<' ? 1 : source[i] == '>' ? -1 : 0;
        if (depth == 0) {
            return i + 1;
        }
    }
    return i;
}

} // namespace

Receiver receiver_before(std::string_view source, TSNode of, MemberSyntax syntax) {
    if (ts_node_start_byte(of) > source.size()) {
        return {};
    }
    const auto root = ts_tree_root_node(of.tree);
    const auto at = before_comments(source, ts_node_start_byte(of), root);
    const auto name_space = syntax.backslash ? namespace_before(source, at) : std::string_view{};
    if (!name_space.empty()) {
        return {.text = name_space, .path = true};
    }
    auto i = skip_back(source, at, space);
    const bool path = i >= 2 && source[i - 2] == ':' && source[i - 1] == ':';
    if (syntax.arrow && i >= 3 && source.substr(i - 3, 3) == "?->") {
        i -= 3;
    } else if (i >= 2 && (path || (syntax.arrow && source[i - 2] == '-' && source[i - 1] == '>') ||
                          (source[i - 2] == '?' && source[i - 1] == '.'))) {
        i -= 2;
    } else if ((i >= 1 && source[i - 1] == '.' && (i < 2 || source[i - 2] != '.')) ||
               (syntax.colon && i >= 1 && i == at && source[i - 1] == ':' &&
                (i < 2 || source[i - 2] != ':'))) {
        i -= 1;
    } else {
        return {};
    }
    if (syntax.global && path && starts_global(source, i)) {
        return {.text = source.substr(i, 2), .path = true};
    }
    const auto access = i;
    if (i > 0 && source[i - 1] == '<') {
        return {}; // HEEx's `<.card>` calls a function in scope
    }
    i = skip_back_lines(source, i);
    if (comment_between(source, i, access)) {
        return {.text = "?", .path = path};
    }
    if (i == 0) {
        return {};
    }
    if (source[i - 1] == ')') {
        // `new Foo(...).m`, or `Foo(...).m` where calling a type constructs
        // it: the receiver is a fresh Foo.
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
            const auto type = ident_ending_at(
                source, before_type_arguments(source, skip_back(source, j, inline_space)));
            if (type.empty()) {
                return {.text = "?", .path = path};
            }
            const auto begin = static_cast<std::uint32_t>(type.data() - source.data());
            const auto before = skip_back(source, begin, inline_space);
            if (before >= 3 && source.substr(before - 3, 3) == "new") {
                return {.text = type, .path = path};
            }
            // `geo.Circle(1).m`: what `geo` is decides, so not a bare Circle.
            if (syntax.type_call && type_like(type) &&
                access_before(source, begin, syntax, root) == begin) {
                return {.text = type, .path = path};
            }
        }
        return {.text = "?", .path = path};
    }
    const auto name = ident_ending_at(source, i);
    if (name.empty()) {
        return {.text = "?", .path = path};
    }
    const auto begin = static_cast<std::uint32_t>(name.data() - source.data());
    // `Curl\Util::run()`: the class by its whole name.
    if (const auto space = syntax.backslash ? namespace_before(source, begin) : std::string_view{};
        !space.empty()) {
        const auto from = static_cast<std::uint32_t>(space.data() - source.data());
        return {.text = source.substr(from, i - from), .path = path};
    }
    return chained(source, begin, name, path, syntax, root);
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
        // (`Shapes::Circle.new`, the whole path being the type): a value or
        // module in the chain is not a type.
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
            const auto begin = static_cast<std::uint32_t>(type.data() - source.data());
            return source.substr(begin, method - begin);
        }
    }
    if (syntax.literal && (syntax.any_case_literal || type_like(type)) &&
        at(skip_fwd(source, i, inline_space)) == '{') {
        return type;
    }
    if (syntax.type_call && type_like(type) &&
        at(at(i) == '<' ? past_type_arguments(source, i) : i) == '(') {
        return type; // `Foo(`, `Repo<User>(`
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

bool union_type(std::string_view source, std::uint32_t end) {
    auto i = past_trivia(source, after_type_arguments(source, end));
    while (i < source.size() && source[i] == '|') {
        i = past_trivia(source, i + 1);
        const auto other = ident_starting_at(source, i);
        i = past_trivia(source, i + static_cast<std::uint32_t>(other.size()));
        if ((other != "null" && other != "undefined") || source.substr(i, 1) == "[") {
            return true; // `null[]` is an array
        }
    }
    return false;
}

std::string_view declared_name_after(std::string_view source, std::uint32_t end) {
    auto i = after_type_arguments(source, end);
    // C#'s `Foo? x`. The `?` touches the type: `o is Foo ? a : b` is a choice.
    const bool nullable = i < source.size() && source[i] == '?';
    i = skip_fwd(source, nullable ? i + 1 : i, inline_space);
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
    const auto two = source.substr(i, 2);
    if (two == "&&" || two == "->") {
        return name; // `o instanceof Foo x && ...`, `case Foo x -> ...`
    }
    return next == ',' || next == ';' || next == ')' || next == '=' || next == '[' ||
                   (next == ':' && !nullable)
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
