#include "engine/index/index_stats.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::indexer {

std::string_view declared_tier(const analysis::parse::Language& language) noexcept {
    if (language.has_type_rules()) {
        return "semantics";
    }
    return language.sources().locals.empty() ? "syntax" : "structure";
}

IndexStats index_stats(const IndexSnapshot& snap,
                       const analysis::parse::LanguageRegistry& registry) {
    IndexStats out;
    out.files = snap.files().size();
    out.symbols = snap.symbol_count();
    out.edges = snap.graph().edge_count();
    std::vector<UnreadFile> data;
    for (const auto& record : snap.files()) {
        if (record->is_config()) {
            ++out.languages["config"].files;
            continue;
        }
        const Extracted& ex = *record->extracted;
        LanguageStats& l = out.languages[ex.summary().language];
        ++l.files;
        l.symbols += ex.summary().defs;
        if (!ex.failure.empty()) {
            ++l.failed;
            out.failures.push_back({record->path, ex.failure});
        } else if (ex.summary().unparsed) {
            ++l.unparsed;
            const auto* language = registry.find(ex.summary().language);
            const bool code = language != nullptr && records_calls(*language);
            (code ? out.unread : data).push_back({record->path, why_unread(*record)});
        } else if (ex.summary().syntax_errors) {
            ++l.parse_errors;
        }
    }
    std::ranges::move(data, std::back_inserter(out.unread));
    for (auto& [id, l] : out.languages) {
        if (const auto* language = registry.find(id)) {
            l.tier = declared_tier(*language);
        }
        out.parse_errors += l.parse_errors;
        out.unparsed += l.unparsed;
        out.failed += l.failed;
    }
    return out;
}

} // namespace ulsp::indexer
