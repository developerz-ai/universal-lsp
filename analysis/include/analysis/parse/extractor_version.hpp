// What a language's cached FileFacts are keyed by beside the file's bytes.
#ifndef ULSP_ANALYSIS_PARSE_EXTRACTOR_VERSION_HPP
#define ULSP_ANALYSIS_PARSE_EXTRACTOR_VERSION_HPP

#include "analysis/grammars.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::parse {

/// Bump when extraction logic changes what FileFacts it produces for the same
/// input: every cached FileFacts keyed by the old value becomes unreachable.
inline constexpr std::string_view kExtractorRevision = "filefacts-34";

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
/// revision, grammar ABI and metadata, queries (highlights excepted: colours shape no
/// facts) and `rules`, the extract::rules_fingerprint of the rest of its plugin.
/// `language_id` is the plugin's language id: when it equals `grammar.id` no field is
/// added, so every official language hashes byte-for-byte as before and its cache stays
/// valid. When they differ (a community language on an official grammar), the id is
/// framed in after the rules, separating the two cache keys.
///
/// The bytes hashed are a contract with every cache on disk: hash them in another order
/// or framing and every language of every user is extracted again.
std::uint64_t extractor_version(const Grammar& grammar, const QuerySources& queries,
                                std::string_view rules, std::string_view language_id);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_EXTRACTOR_VERSION_HPP
