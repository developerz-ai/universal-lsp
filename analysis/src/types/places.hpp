// Where a file writes the names of its types, as far as that matters: `Kit` in `class Spec extends
// Base` is the `Kit` of `Base`, and in the class beside it the package's. A solved type has the
// name alone, so its hint says where it is written (extract::kWrittenIn), and the resolver looks it
// up there. Java, C#, Kotlin and Swift.
#ifndef ULSP_ANALYSIS_SRC_TYPES_PLACES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_PLACES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types {

/// `span` as the key of a map.
constexpr std::uint64_t key(extract::Span span) noexcept {
    return (std::uint64_t{span.begin} << 32U) | span.end;
}

class Places {
public:
    /// Whether a name at a byte is that of a type which a class or a function around it declares:
    /// Tier 3 tells those apart itself (extract::kLocalType), and no such use is one of the name.
    using Hidden = std::function<bool(std::uint32_t at, std::string_view name)>;

    /// `facts` outlives it; `hidden` is asked here alone.
    Places(const extract::FileFacts& facts, const Hidden& hidden);

    /// `hint`, to be read in definition `at` (kNone: in none), with the places of each type's name
    /// in it that is written elsewhere.
    std::string seen_from(std::uint32_t at, std::string hint) const;

private:
    /// The definition around `def` that gives names a meaning of their own, as a row and one:
    /// a class with a base or with types in it, a C# namespace, a Swift extension. 0: the file.
    std::uint32_t place(std::uint32_t def) const;
    void find_places();
    void find_words(const Hidden& hidden);
    void written(std::string_view word, std::uint32_t here);
    /// `hint` as it is read in place `here`, and the steps of a path behind its type.
    void mark(std::uint32_t here, std::string_view hint, std::string& out) const;
    void steps(std::string_view path, std::string& out) const;

    const extract::FileFacts& facts_;
    std::vector<std::uint32_t> places_; // by definition; empty: the whole file is one place
    StringMap<std::vector<std::uint32_t>> words_; // where each first name of a path stands, sorted
};

/// `hint`, whose types written in place (extract::kInPlace, TypeScript's) are counted from the
/// start of the file, as said in definition `in`.
std::string counted_from(const extract::FileFacts& facts, std::uint32_t in, std::string hint);

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_SRC_TYPES_PLACES_HPP
