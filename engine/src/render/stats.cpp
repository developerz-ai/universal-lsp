#include "engine/render/stats.hpp"

#include <algorithm>
#include <cstdint>
#include <span>

namespace ulsp::render {

void set_stats(rpc::MutDoc& doc, rpc::MutVal object, const indexer::IndexStats& stats) {
    const auto count = [&](rpc::MutVal into, std::string_view key, std::size_t n) {
        doc.set(into, key, doc.integer(static_cast<std::int64_t>(n)));
    };
    count(object, "edges", stats.edges);
    count(object, "parse_errors", stats.parse_errors);
    count(object, "unparsed", stats.unparsed);
    count(object, "failed", stats.failed);
    const auto languages = doc.object();
    for (const auto& [id, l] : stats.languages) {
        const auto lang = doc.object();
        if (!l.tier.empty()) {
            doc.set(lang, "tier", doc.string(l.tier));
        }
        count(lang, "files", l.files);
        count(lang, "symbols", l.symbols);
        count(lang, "parse_errors", l.parse_errors);
        count(lang, "unparsed", l.unparsed);
        count(lang, "failed", l.failed);
        doc.set(languages, id, lang);
    }
    doc.set(object, "languages", languages);
    const auto unread = [&](std::string_view key, std::span<const indexer::UnreadFile> files) {
        const auto list = doc.array();
        for (const auto& f : files) {
            const auto item = doc.object();
            doc.set(item, "path", doc.string(f.path));
            doc.set(item, "reason", doc.string(f.reason));
            doc.push(list, item);
        }
        doc.set(object, key, list);
    };
    constexpr std::size_t listed = 20;
    unread("failures", stats.failures);
    unread("unparsed_files", std::span(stats.unread).first(std::min(stats.unread.size(), listed)));
}

} // namespace ulsp::render
