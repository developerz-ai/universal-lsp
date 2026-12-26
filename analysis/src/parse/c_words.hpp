// The words of C and C++ that say how a declaration goes on (prefix_macros.cpp).
#ifndef ULSP_ANALYSIS_SRC_PARSE_C_WORDS_HPP
#define ULSP_ANALYSIS_SRC_PARSE_C_WORDS_HPP

#include "c_tokens.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace ulsp::analysis::parse {

/// No type comes before one of these: a word that does is a macro.
inline constexpr auto kStarts = std::to_array<Text>(
    {"auto",     "bool",   "char",     "class",     "consteval", "constexpr", "constinit",
     "decltype", "double", "enum",     "explicit",  "extern",    "float",     "friend",
     "inline",   "int",    "long",     "namespace", "private",   "protected", "public",
     "register", "short",  "signed",   "static",    "struct",    "template",  "typedef",
     "typename", "union",  "unsigned", "using",     "virtual",   "void"});
static_assert(std::ranges::is_sorted(kStarts), "searched by halves");

/// A declaration goes on being at its start after these.
inline constexpr auto kPrefixes =
    std::to_array<Text>({"consteval", "constexpr", "constinit", "explicit", "extern", "friend",
                         "inline", "static", "virtual"});
static_assert(std::ranges::is_sorted(kPrefixes), "searched by halves");

/// What the declaration of a function goes on with behind its parameters.
inline constexpr auto kSuffixes = std::to_array<Text>(
    {"const", "final", "noexcept", "override", "requires", "throw", "try", "volatile"});
static_assert(std::ranges::is_sorted(kSuffixes), "searched by halves");

template <std::size_t N>
bool among(const std::array<Text, N>& words, Text word) {
    return std::ranges::binary_search(words, word);
}

/// A word behind one of these is no variable's name: it is a type's, or in an expression.
inline constexpr auto kNoType = std::to_array<Text>(
    {"_Atomic", "case",  "class",   "co_await", "co_return", "co_yield", "const",   "delete",
     "do",      "else",  "enum",    "goto",     "new",       "register", "return",  "sizeof",
     "struct",  "throw", "typedef", "typename", "union",     "using",    "volatile"});
static_assert(std::ranges::is_sorted(kNoType), "searched by halves");

/// `int n __attribute__((unused));`: the grammar has a place for these.
inline constexpr auto kAttributes =
    std::to_array<Text>({"_Alignas", "__asm", "__asm__", "__attribute", "__attribute__",
                         "__declspec", "alignas", "asm", "noexcept"});
static_assert(std::ranges::is_sorted(kAttributes), "searched by halves");

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_SRC_PARSE_C_WORDS_HPP
