// What a language's cached FileFacts are keyed by beside the file's bytes.
#ifndef ULSP_ANALYSIS_PARSE_EXTRACTOR_VERSION_HPP
#define ULSP_ANALYSIS_PARSE_EXTRACTOR_VERSION_HPP

#include "analysis/grammars.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::parse {

/// Bump when extraction logic changes what FileFacts it produces for the same
/// input: every cached FileFacts keyed by the old value becomes unreachable.
inline constexpr std::string_view kExtractorRevision = "filefacts-37-r2-engine";

/// One language's query files; a view is empty when it has none.
struct QuerySources {
    /// The plugin's tags.scm, or the grammar's own when the plugin has none.
    std::string_view tags;
    std::string_view facts;
    std::string_view locals;
    std::string_view injections;
    std::string_view highlights;
};

/// Hash of everything that shapes a language's FileFacts: engine version, extractor
/// revision, the language's id when it is not its grammar's (an installed plugin's
/// `starlark` on the Python grammar), grammar ABI and metadata, queries (highlights
/// excepted: colours shape no facts) and `rules`, the extract::rules_fingerprint of
/// the rest of its plugin.
///
/// The bytes hashed are a contract with every cache on disk: hash them in another order
/// or framing and every language of every user is extracted again. A language whose id
/// is its grammar's (every official one) hashes exactly what it did before ids were
/// apart; extractor_version_test pins those bytes.
std::uint64_t extractor_version(std::string_view language_id, const Grammar& grammar,
                                const QuerySources& queries, std::string_view rules);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_EXTRACTOR_VERSION_HPP
