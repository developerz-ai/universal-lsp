#include "global_paths.hpp"

#include "text_scan.hpp"

#include <algorithm>
#include <array>
#include <span>

namespace ulsp::analysis::extract::detail {
namespace {

// What is reserved and is no scope, sorted. `crate`, `self` and `super` of Rust are one; `final`
// and `override` of C++ may be a name.
constexpr auto kCpp = std::to_array<std::string_view>({"alignas",
                                                       "alignof",
                                                       "and",
                                                       "asm",
                                                       "auto",
                                                       "bool",
                                                       "break",
                                                       "case",
                                                       "catch",
                                                       "char",
                                                       "char16_t",
                                                       "char32_t",
                                                       "char8_t",
                                                       "class",
                                                       "co_await",
                                                       "co_return",
                                                       "co_yield",
                                                       "concept",
                                                       "const",
                                                       "const_cast",
                                                       "consteval",
                                                       "constexpr",
                                                       "constinit",
                                                       "continue",
                                                       "decltype",
                                                       "default",
                                                       "delete",
                                                       "do",
                                                       "double",
                                                       "dynamic_cast",
                                                       "else",
                                                       "enum",
                                                       "explicit",
                                                       "export",
                                                       "extern",
                                                       "false",
                                                       "float",
                                                       "for",
                                                       "friend",
                                                       "goto",
                                                       "if",
                                                       "inline",
                                                       "int",
                                                       "long",
                                                       "mutable",
                                                       "namespace",
                                                       "new",
                                                       "noexcept",
                                                       "not",
                                                       "nullptr",
                                                       "operator",
                                                       "or",
                                                       "private",
                                                       "protected",
                                                       "public",
                                                       "register",
                                                       "reinterpret_cast",
                                                       "requires",
                                                       "return",
                                                       "short",
                                                       "signed",
                                                       "sizeof",
                                                       "static",
                                                       "static_assert",
                                                       "static_cast",
                                                       "struct",
                                                       "switch",
                                                       "template",
                                                       "this",
                                                       "thread_local",
                                                       "throw",
                                                       "true",
                                                       "try",
                                                       "typedef",
                                                       "typeid",
                                                       "typename",
                                                       "union",
                                                       "unsigned",
                                                       "using",
                                                       "virtual",
                                                       "void",
                                                       "volatile",
                                                       "wchar_t",
                                                       "while",
                                                       "xor"});
constexpr auto kRust = std::to_array<std::string_view>(
    {"as",     "async", "await", "break",  "const", "continue", "dyn",    "else",   "enum",
     "extern", "false", "fn",    "for",    "if",    "impl",     "in",     "let",    "loop",
     "match",  "mod",   "move",  "mut",    "pub",   "ref",      "return", "static", "struct",
     "trait",  "true",  "type",  "unsafe", "use",   "where",    "while",  "yield"});
static_assert(std::ranges::is_sorted(kCpp) && std::ranges::is_sorted(kRust));

} // namespace

bool starts_global(std::string_view s, std::uint32_t at, GlobalPath how) {
    if (how == GlobalPath::none) {
        return false;
    }
    if (how == GlobalPath::after_space) {
        return ident_ending_at(s, at).empty() &&
               (at == 0 || std::string_view(")]}\"'").find(s[at - 1]) == std::string_view::npos);
    }
    const auto before = skip_back_lines(s, at);
    if (comment_between(s, before, at)) {
        return false; // `ns /**/ ::f()`
    }
    const auto word = ident_ending_at(s, before);
    if (word.empty()) {
        return before == 0 || (s[before - 1] != '>' && s[before - 1] != ')');
    }
    const std::span<const std::string_view> reserved =
        how == GlobalPath::rust ? std::span<const std::string_view>(kRust) : kCpp;
    const auto front = s.substr(0, before - word.size());
    const bool raw = how == GlobalPath::rust && front.ends_with("r#"); // `r#dyn` is a name
    return before < at && !raw && std::ranges::binary_search(reserved, word);
}

} // namespace ulsp::analysis::extract::detail
