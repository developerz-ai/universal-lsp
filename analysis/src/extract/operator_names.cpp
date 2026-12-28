#include "analysis/extract/operator_names.hpp"

#include "analysis/extract/code_words.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::extract {
namespace {

constexpr std::string_view kOperator = "operator";

constexpr bool space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/// What an operator is made of, in any language that has them. No `.`: see sign_alone().
constexpr bool sign(char c) noexcept {
    return std::string_view("!%&*+-/:<=>?@[]^|~()").find(c) != std::string_view::npos;
}

std::string_view skip_space(std::string_view text) {
    while (!text.empty() && space(text.front())) {
        text.remove_prefix(1);
    }
    return text;
}

/// The identifier `text` starts with; empty for a number.
std::string_view word(std::string_view text) {
    if (text.empty() || (text.front() >= '0' && text.front() <= '9')) {
        return {};
    }
    const auto end = std::ranges::find_if_not(text, name_byte);
    return text.substr(0, static_cast<std::size_t>(end - text.begin()));
}

template <std::size_t N>
bool one_of(std::string_view text, const std::array<std::string_view, N>& words) {
    return std::ranges::find(words, text) != words.end();
}

/// How long the `<...>` is that `text` starts with; 0 for none, or one without an end.
std::size_t arguments(std::string_view text) {
    std::size_t depth = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        depth += text[i] == '<' ? 1U : 0U;
        depth -= text[i] == '>' && depth != 0 ? 1U : 0U;
        if (depth == 0) {
            return text[i] == '>' ? i + 1 : 0;
        }
    }
    return 0;
}

/// `std::vector<T>`: how long the path is that `text` starts with.
std::size_t path(std::string_view text) {
    std::size_t at = text.starts_with("::") ? 2 : 0;
    for (;;) {
        const auto name = word(text.substr(at));
        if (name.empty()) {
            return 0;
        }
        at += name.size();
        at += arguments(text.substr(at));
        if (!text.substr(at).starts_with("::") || word(text.substr(at + 2)).empty()) {
            return at;
        }
        at += 2;
    }
}

/// The type of a conversion: `const char*`, `unsigned long`, `std::vector<T>&`. No more of a
/// sentence than its first word.
struct Type {
    std::size_t size = 0;
    bool word = false; // which English may have as well
};

Type type(std::string_view text) {
    static constexpr std::array<std::string_view, 2> qualifiers{"const", "volatile"};
    static constexpr std::array<std::string_view, 13> built_in{
        "bool", "char", "char8_t", "char16_t", "char32_t", "double", "float",
        "int",  "long", "short",   "signed",   "unsigned", "wchar_t"};
    std::size_t end = 0;
    std::size_t names = 0;
    bool plain = false; // one name, and nothing said of it
    bool said = false;
    for (;;) {
        const auto rest = skip_space(text.substr(end));
        const auto at = text.size() - rest.size();
        const auto next = word(rest);
        if (one_of(next, qualifiers)) {
            end = at + next.size();
            said = true;
        } else if (one_of(next, built_in) && (names == 0 || !plain)) {
            end = at + next.size();
            ++names;
            said = true;
        } else if (const auto size = names == 0 ? path(rest) : 0; size != 0) {
            end = at + size;
            ++names;
            plain = true;
            said = said || size != next.size();
        } else if (names != 0 && (rest.starts_with('*') || rest.starts_with('&'))) {
            end = at + 1;
            said = true;
        } else {
            return {.size = names == 0 ? 0 : end, .word = !said};
        }
    }
}

/// Whether a name may end where `rest` begins: in front of a space, or of what closes a remark.
bool ends(std::string_view rest) {
    constexpr std::string_view closes = ",;?!\"'`)]}";
    return rest.empty() || space(rest.front()) || closes.find(rest.front()) != rest.npos ||
           rest == "." || rest.starts_with(". ");
}

/// How long the operator is that `text` starts with, the longest there is.
std::size_t known_sign(std::string_view text) {
    static constexpr std::array<std::string_view, 41>
        signs{"->*", "<=>", "<<=", ">>=", "[]", "()", "->",  "++", "--", "<<", ">>",
              "<=",  ">=",  "==",  "!=",  "&&", "||", "+=",  "-=", "*=", "/=", "%=",
              "^=",  "&=",  "|=",  "+",   "-",  "*",  "/",   "%",  "^",  "&",  "|",
              "~",   "!",   "=",   "<",   ">",  ",",  "[]=", "~/"}; // Dart's
    std::size_t out = 0;
    for (const auto each : signs) {
        out = text.starts_with(each) ? std::max(out, each.size()) : out;
    }
    return out;
}

/// How long the `[]` or `()` is that `text` starts with, with or without a space in it; 0 for none.
std::size_t brackets(std::string_view text) {
    if (!text.starts_with('[') && !text.starts_with('(')) {
        return 0;
    }
    const auto inside = skip_space(text.substr(1));
    const bool closed = inside.starts_with(text.front() == '[' ? ']' : ')');
    return closed ? text.size() - inside.size() + 1 : 0;
}

struct Leaf {
    std::size_t size = 0;
    bool maybe_words = false;
};

/// `operator[]`, `operator bool`, `operator new[]`, `operator""_km` or `~Till`.
Leaf leaf(std::string_view text) {
    if (text.starts_with('~')) {
        const auto name = word(text.substr(1));
        return {.size = name.empty() ? 0 : 1 + name.size()};
    }
    if (word(text) != kOperator) {
        return {};
    }
    const auto rest = skip_space(text.substr(kOperator.size()));
    const auto at = text.size() - rest.size();
    if (const auto size = std::max(known_sign(rest), brackets(rest)); size != 0) {
        // `the operator, which`, and not `operator,(int)`.
        const bool pause = rest.front() == ',' && size != rest.size() && space(rest[size]);
        return {.size = pause ? 0 : at + size};
    }
    if (rest.starts_with("\"\"")) {
        const auto suffix = skip_space(rest.substr(2));
        const auto name = word(suffix);
        return {.size = name.empty() ? 0 : text.size() - suffix.size() + name.size()};
    }
    if (const auto name = word(rest); name == "new" || name == "delete" || name == "co_await") {
        const auto behind = skip_space(rest.substr(name.size()));
        const auto array = behind.starts_with('[') ? brackets(behind) : 0;
        return {.size = array == 0 ? at + name.size() : text.size() - behind.size() + array};
    }
    const auto [size, words] = type(rest);
    return size == 0 ? Leaf{} : Leaf{.size = at + size, .maybe_words = words};
}

/// How long the first word of `text` is when it is a sign: `==`, `[]=`, and Haskell's `<.>`. A dot
/// at its end is the sentence's, unless one is at its front too: `.&.`.
std::size_t sign_alone(std::string_view text) {
    const auto end = std::ranges::find_if_not(text, [](char c) { return sign(c) || c == '.'; });
    const auto all = text.substr(0, static_cast<std::size_t>(end - text.begin()));
    const auto signs = all.find_last_not_of('.') + 1; // 0: there are dots alone
    const auto size = signs != 0 && all.starts_with('.') ? all.size() : signs;
    return ends(text.substr(size)) ? size : 0;
}

/// How long the parameters are that `text` starts with; 0 for none.
std::size_t parameters(std::string_view text) {
    std::size_t depth = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        depth += text[i] == '(' ? 1U : 0U;
        depth -= text[i] == ')' && depth != 0 ? 1U : 0U;
        if (depth == 0) {
            return text[i] == ')' ? i + 1 : 0;
        }
    }
    return 0;
}

} // namespace

std::string operator_spelling(std::string_view written) {
    std::string out;
    bool gap = false;
    for (std::size_t i = 0; i < written.size(); ++i) {
        const auto rest = written.substr(i);
        if (rest.starts_with("/*") || rest.starts_with("//")) {
            const bool line = rest[1] == '/';
            const auto end = rest.find(line ? "\n" : "*/", 2);
            i = end == std::string_view::npos ? written.size() : i + end + (line ? 0 : 1);
            gap = true;
            continue;
        }
        const char c = written[i];
        if (space(c) || rest.starts_with("\\\n") || rest.starts_with("\\\r")) {
            gap = true;
            continue;
        }
        const char last = out.empty() ? '\0' : out.back();
        const bool behind_sign = last != '\0' && std::string_view("*&>,").find(last) != rest.npos;
        const bool apart = name_byte(c) ? (gap && name_byte(last)) || behind_sign
                                        : c == ':' && out == kOperator; // `operator ::shop::Till`
        if (apart) {
            out += ' ';
        }
        out += c;
        gap = false;
    }
    return out;
}

std::string_view operator_key(std::string_view name) {
    const auto rest = name.substr(std::min(kOperator.size(), name.size()));
    return name.starts_with(kOperator) && !rest.empty() && sign(rest.front()) ? rest : name;
}

std::vector<std::string> operator_lookups(std::string_view name) {
    const std::string key(operator_key(name));
    if (key.empty() || !sign(key.front()) || !word(std::string_view(key).substr(1)).empty()) {
        return {std::string(name)}; // `operator bool`, `~Till`
    }
    return {std::string(kOperator) + key, key};
}

std::optional<AskedOperator> asked_operator(std::string_view text) {
    AskedOperator out;
    auto rest = text;
    if (const auto colon = text.find_first_of(": \t\n"); // `src/till.cpp:Till::~Till`
        colon != std::string_view::npos && text[colon] == ':' &&
        text.substr(0, colon).find('.') != std::string_view::npos) {
        out.file = text.substr(0, colon);
        rest.remove_prefix(colon + 1);
    }
    out.rooted = rest.starts_with("::");
    rest.remove_prefix(out.rooted ? 2 : 0);
    const auto owned = rest;
    for (auto name = word(rest); !name.empty() && name != kOperator; name = word(rest)) {
        const auto after = rest.substr(name.size() + arguments(rest.substr(name.size())));
        const bool one = !after.empty() && std::string_view(".#\\").find(after[0]) != after.npos;
        if (!one && !after.starts_with("::")) {
            return std::nullopt;
        }
        out.owner = owned.substr(0, owned.size() - after.size());
        rest = after.substr(one ? 1 : 2);
    }
    auto [size, maybe_words] = leaf(rest);
    if (size == 0) {
        size = sign_alone(rest);
        out.bare = out.owner.empty() && out.file.empty();
        if (out.bare && size != text.size()) {
            return std::nullopt;
        }
    }
    const auto given = parameters(rest.substr(size));
    if (size == 0 || !ends(rest.substr(size + given))) {
        return std::nullopt;
    }
    out.name = operator_spelling(rest.substr(0, size));
    out.size = text.size() - rest.size() + size + given;
    out.maybe_words = maybe_words && out.owner.empty() && out.file.empty() && given == 0;
    return out;
}

} // namespace ulsp::analysis::extract
