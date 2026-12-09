#include "engine/index/index_stats.hpp"

namespace ulsp::indexer {

IndexStats index_stats(const IndexSnapshot& snap) {
    IndexStats out;
    out.files = snap.files().size();
    out.symbols = snap.symbol_count();
    out.edges = snap.graph().edge_count();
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
        } else if (ex.summary().syntax_errors) {
            ++l.parse_errors;
        }
    }
    for (const auto& [id, l] : out.languages) {
        out.parse_errors += l.parse_errors;
        out.unparsed += l.unparsed;
        out.failed += l.failed;
    }
    return out;
}

} // namespace ulsp::indexer
