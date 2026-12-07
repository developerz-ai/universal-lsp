// What a language contributes to extraction beyond its grammar's tags.scm.
// Today the built-in table (builtin_rules*.cpp) fills these; the Lua plugin
// layer will build the same struct from a plugin's rule tables, so nothing in
// extraction knows where a rule came from.
//
// Query capture vocabulary, shared by tags.scm and `facts_query`:
//   @definition.<kind> + @name [+ @doc] [+ @qualifier]
//                                         kind: see DefKind (to_string names);
//                                         @qualifier: an explicit owner (Go
//                                         receiver, Rust impl type, C++ Foo::)
//   @reference.<context> + @name          context: see RefContext; tags.scm
//                                         aliases: class, implementation, send
//   @import + @import.source + @import.name   one statement, its spec, bound names
//   @test | @test.suite [+ @name]         a test or a test group
//   @literal.<label>                      a plugin-declared string worth linking
// Captures starting with `_` are predicate helpers. A `definition.` or
// `reference.` capture with an unknown suffix is a ConfigError when the
// language is first used.
#ifndef ULSP_ANALYSIS_EXTRACT_RULES_HPP
#define ULSP_ANALYSIS_EXTRACT_RULES_HPP

#include "analysis/parse/query_runner.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::analysis::extract {

enum class Visibility : std::uint8_t { unspecified, public_, protected_, private_, internal };

/// Modifier bits on a definition.
namespace modifier {
inline constexpr std::uint16_t static_ = 1U << 0U;
inline constexpr std::uint16_t async_ = 1U << 1U;
inline constexpr std::uint16_t abstract_ = 1U << 2U;
inline constexpr std::uint16_t const_ = 1U << 3U;
inline constexpr std::uint16_t exported = 1U << 4U;
inline constexpr std::uint16_t override_ = 1U << 5U;
inline constexpr std::uint16_t virtual_ = 1U << 6U;
inline constexpr std::uint16_t final_ = 1U << 7U;
inline constexpr std::uint16_t readonly_ = 1U << 8U;
inline constexpr std::uint16_t count = 9;
} // namespace modifier

/// A token in a definition's head (before its name) that sets visibility or modifiers.
struct KeywordRule {
    std::string token;
    Visibility visibility = Visibility::unspecified;
    std::uint16_t modifiers = 0;
};

/// Visibility implied by the spelling of the name itself.
enum class NameVisibility : std::uint8_t {
    none,
    /// Go: `Exported` is public, `local` is private.
    capitalized_is_public,
    /// Python: `_private` is private, everything else unspecified.
    underscore_is_private,
};

struct ExtractionRules {
    /// Extra patterns in the vocabulary above, run after tags.scm.
    std::string facts_query;
    /// A locals query; when present, backs `#is-not? local` in tags and facts.
    std::string locals_query;
    /// An injections query; regions in a registered language are extracted too.
    std::string injections_query;
    /// Joins nested definition names into a qualified name.
    std::string qualifier = ".";
    std::vector<KeywordRule> keywords;
    /// Parent node types whose head tokens belong to the definition they wrap
    /// (`export_statement`, `decorated_definition`).
    std::vector<std::string> wrappers;
    NameVisibility name_visibility = NameVisibility::none;
    std::uint32_t match_limit = parse::kDefaultMatchLimit;
};

/// The built-in rules for `language_id`; empty rules for a language without any.
const ExtractionRules& builtin_rules(std::string_view language_id);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_RULES_HPP
