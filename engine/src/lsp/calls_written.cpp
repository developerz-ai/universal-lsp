#include "lsp/calls_written.hpp"

#include "engine/index/callers.hpp"

#include <algorithm>
#include <functional>

namespace ulsp::lsp::detail {

using analysis::extract::Span;

Called called(const indexer::IndexSnapshot& snap, std::uint32_t node, indexer::FileRefs& read) {
    Called out;
    auto all = indexer::types_made_by(snap, node, read.constructors());
    all.push_back(node);
    for (const auto each : all) {
        if (const auto row = snap.graph().ref(each).row; row != indexer::kNoIndex) {
            out.names.emplace(snap.symbols().name(row), each);
            const auto twins = snap.graph().entity(each);
            out.nodes.insert(out.nodes.end(), twins.begin(), twins.end());
        }
    }
    return out;
}

Written written(const indexer::IndexSnapshot& snap, std::uint32_t source, const Called& used,
                indexer::EdgeProof edge, indexer::FileRefs& read) {
    Written out;
    for (const auto& [name, node] : used.names) {
        auto sites = indexer::sites_between(snap, source, used.nodes, name, edge, {}, &read);
        std::erase_if(sites, [](const auto& s) { return s.import; }); // which calls nothing
        // Beside a call by its name what only reads that is none. Without one something else says
        // it is: Kotlin's `till.level` calls Java's `getLevel()`.
        const bool calls =
            std::ranges::any_of(sites, std::logical_not{}, &indexer::ReferenceSite::reads);
        if (calls) {
            std::erase_if(sites, [](const auto& s) { return s.reads; });
        }
        if (std::ranges::any_of(sites, &indexer::ReferenceSite::certain)) {
            std::erase_if(sites, [](const auto& s) { return !s.certain; });
        }
        for (const auto& site : sites) {
            out.reads = out.reads || site.reads;
            out.sites.emplace_back(site, name);
        }
    }
    return out;
}

std::vector<Span> spans(const Written& written, const std::optional<Places::Text>& text) {
    std::vector<Span> out;
    if (!text) {
        return out;
    }
    out.reserve(written.sites.size());
    for (const auto& [site, name] : written.sites) {
        out.push_back(identifier_in(text->locator->text(), {site.begin, site.end}, name));
    }
    return out;
}

Symbol end_of(Service& service, const Symbol& of, std::uint32_t node, bool certain,
              const std::stop_token& stop) {
    const auto& ref = of.snap->graph().ref(node);
    if (ref.row != indexer::kNoIndex) {
        return symbol_for_row(service, of.folder, of.snap, ref.row, certain, stop);
    }
    return {.folder = of.folder,
            .snap = of.snap,
            .view = {},
            .certain = certain,
            .name = {},
            .module = ref.file};
}

} // namespace ulsp::lsp::detail
