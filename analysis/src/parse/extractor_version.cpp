#include "analysis/parse/extractor_version.hpp"

#include "analysis/extract/rules_from_plugin.hpp"
#include "engine/core/hash.hpp"
#include "engine/version.h"

#include <string>

namespace ulsp::analysis::parse {

using extract::append_framed;

std::uint64_t extractor_version(std::string_view language_id, const Grammar& grammar,
                                const QuerySources& queries, std::string_view rules) {
    std::string acc;
    append_framed(acc, ULSP_VERSION_STRING);
    append_framed(acc, kExtractorRevision);
    if (language_id != grammar.id) {
        // One frame more, which no official language has; no grammar id reads "language:".
        append_framed(acc, "language:" + std::string(language_id));
    }
    append_framed(acc, grammar.id);
    append_framed(acc, std::to_string(ts_language_abi_version(grammar.language)));
    if (const auto* meta = ts_language_metadata(grammar.language)) {
        append_framed(acc, std::to_string(meta->major_version) + "." +
                               std::to_string(meta->minor_version) + "." +
                               std::to_string(meta->patch_version));
    }
    append_framed(acc, queries.tags);
    append_framed(acc, queries.facts);
    append_framed(acc, queries.locals);
    append_framed(acc, queries.injections);
    acc += rules;
    return core::hash64(acc);
}

} // namespace ulsp::analysis::parse
