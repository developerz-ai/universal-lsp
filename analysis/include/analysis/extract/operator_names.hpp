// The names of what a program runs without writing them: an operator, a conversion, a destructor.
// Extraction gives each one spelling, however the code spaces it, and a question is read with the
// same one: `operator==`, `operator new[]`, `operator""_km`, `operator const char*`, `~Till`.
// C#, Dart, Ruby, Scala and Swift have the sign alone for a name: `==`.
#ifndef ULSP_ANALYSIS_EXTRACT_OPERATOR_NAMES_HPP
#define ULSP_ANALYSIS_EXTRACT_OPERATOR_NAMES_HPP

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

/// `operator ==` is `operator==`, `operator  char const *` is `operator char const*`: a space
/// where two words would be one, behind a comma and between a `*` or `&` and a word. Comments are
/// left out.
std::string operator_spelling(std::string_view written);

/// What names of one operator have in common: `==` of `operator==` and of `==`. Any other name,
/// `operator bool` too, is its own.
std::string_view operator_key(std::string_view name);

/// Where `operator` starts in the qualified name of one, `shop::Till::operator std::string`: what
/// is behind it is its own name, separators and all. npos in any other.
inline std::size_t operator_in(std::string_view qualified) {
    constexpr std::string_view word = "operator";
    for (auto at = qualified.find(word); at != std::string_view::npos;
         at = qualified.find(word, at + 1)) {
        const auto byte = [&](std::size_t i) {
            const auto c = static_cast<unsigned char>(qualified[i]);
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '_' || c >= 0x80U;
        };
        if ((at == 0 || !byte(at - 1)) && at + word.size() < qualified.size() &&
            !byte(at + word.size())) {
            return at;
        }
    }
    return std::string_view::npos;
}

/// Under which names an index has to look for all of one operator_key(), whatever else each finds:
/// `operator==` and `==`.
std::vector<std::string> operator_lookups(std::string_view name);

/// An operator, a conversion or a destructor as a question writes it.
struct AskedOperator {
    /// `till.cpp` of `till.cpp:Till::~Till`; empty where none is written.
    std::string file;
    /// `shop::Till` of `shop::Till::operator[]`, and of `::shop::Till::operator[]`.
    std::string owner;
    /// operator_spelling() of the rest, without the parameters: `operator()` of `operator()(int)`.
    std::string name;
    /// How much of the text it is, from the file to the parameters.
    std::size_t size = 0;
    /// `::` before all of it: nothing is around the owner.
    bool rooted = false;
    /// `==`: a sign, and no word or owner that says it is meant as a name.
    bool bare = false;
    /// `operator precedence`: a conversion to the type `precedence`, or two words of English.
    bool maybe_words = false;
};

/// The one `text` starts with. A bare sign has to be all of it: elsewhere it is part of an
/// expression (`a == b`).
std::optional<AskedOperator> asked_operator(std::string_view text);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_OPERATOR_NAMES_HPP
