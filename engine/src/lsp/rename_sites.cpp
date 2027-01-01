#include "lsp/rename_sites.hpp"

#include "engine/core/hash.hpp"
#include "index/proven_elsewhere.hpp"
#include "index/trusted_sites.hpp"
#include "lsp/rename_refusals.hpp"

#include <algorithm>
#include <cstdint>
#include <set>
#include <vector>

namespace ulsp::lsp::detail {

const analysis::parse::LocalNames::Use* own_use(const std::optional<Local>& own,
                                                std::string_view uri, std::uint32_t begin) {
    if (!own || own->view->uri() != uri) {
        return nullptr;
    }
    const auto* use = own->names->at(begin);
    return use != nullptr && use->variable == own->variable ? use : nullptr;
}

FilesByUri files_by_uri(Service& service, const Symbol& symbol) {
    FilesByUri out;
    if (symbol.snap && symbol.row != kNoRow) {
        for (std::uint32_t f = 0; f < symbol.snap->files().size(); ++f) {
            out.emplace(service.uri_for(*symbol.folder, symbol.snap->files()[f]->path), f);
        }
    }
    return out;
}

IndexedPlaces indexed_places(const FilesByUri& files, const Symbol& symbol,
                             const std::vector<Site>& sites) {
    IndexedPlaces out;
    for (std::size_t i = 0; i < sites.size(); ++i) {
        const auto file = files.find(sites[i].text.uri);
        if (file != files.end() && spelled(sites[i], symbol.name)) {
            out.places.push_back({file->second, sites[i].span.begin, sites[i].certain});
            out.site.push_back(i);
        }
    }
    return out;
}

/// Drops those of `sites` that `left` says, all at once: ten thousand may go.
static void leave(std::vector<Site>& sites, const std::vector<bool>& left) {
    std::size_t at = 0;
    std::erase_if(sites, [&](const Site&) { return left[at++]; });
}

void settle_sites(Service& service, const FilesByUri& files, const std::vector<Symbol>& symbols,
                  const std::optional<Local>& own, std::vector<std::vector<Site>>& sites,
                  const std::stop_token& stop) {
    if (files.empty()) {
        return;
    }
    const auto& snap = *symbols.front().snap;
    const auto known = static_cast<std::size_t>(std::ranges::find(symbols, kNoRow, &Symbol::row) -
                                                symbols.begin());
    std::vector<IndexedPlaces> indexed;
    indexed.reserve(known);
    for (std::size_t s = 0; s < known; ++s) {
        indexed.push_back(indexed_places(files, symbols[s], sites[s]));
    }
    std::vector<indexer::SymbolPlaces> asked;
    asked.reserve(known);
    for (std::size_t s = 0; s < known; ++s) {
        asked.push_back({snap.row_node(symbols[s].row), indexed[s].places});
    }
    const auto scan = name_scan(service, symbols.front(), 0, stop);
    const auto meanings = indexer::site_meanings(snap, asked, scan);
    for (std::size_t s = 0; s < known; ++s) {
        std::vector<indexer::ReferenceSite> places;
        for (const auto& [file, begin, certain] : indexed[s].places) {
            const auto end = begin + static_cast<std::uint32_t>(symbols[s].name.size());
            places.push_back({.file = file, .begin = begin, .end = end, .certain = certain});
        }
        const auto renamed = indexer::by_another_name(snap, asked[s].node, places, scan);
        std::vector<bool> left(sites[s].size(), false);
        for (std::size_t k = 0; k < indexed[s].site.size(); ++k) {
            Site& at = sites[s][indexed[s].site[k]];
            if (at.declaration || (s == 0 && own_use(own, at.text.uri, at.span.begin) != nullptr)) {
                continue;
            }
            if ((meanings[s][k] == indexer::SiteMeaning::other && !at.by_text) || renamed[k]) {
                left[indexed[s].site[k]] = true;
            } else if (meanings[s][k] != indexer::SiteMeaning::listed) {
                at.certain = !at.overloaded &&
                             (at.by_text || meanings[s][k] == indexer::SiteMeaning::subject);
            }
        }
        leave(sites[s], left);
    }
}

void add_trusted(Places& places, const FilesByUri& files, const Symbol& symbol,
                 std::vector<Site>& sites) {
    if (files.empty()) {
        return;
    }
    const auto& snap = *symbol.snap;
    const auto trusted = indexer::trusted_sites(snap, snap.row_node(symbol.row));
    if (trusted.empty()) {
        return;
    }
    for (const auto& s : trusted) {
        if (const auto text = places.file(*symbol.folder, snap.files()[s.file]->path)) {
            const auto end = static_cast<std::uint32_t>(text->locator->text().size());
            sites.push_back({*text, {std::min(s.begin, end), std::min(s.end, end)}, false});
        }
    }
    unique_sites(sites); // of two at one place the one that is not proven stays
}

void leave_proven_elsewhere(const FilesByUri& files, const Symbol& symbol,
                            const std::optional<Local>& own, std::vector<Site>& sites) {
    if (files.empty()) {
        return;
    }
    const auto [places, site] = indexed_places(files, symbol, sites);
    std::set<std::uint32_t> read;
    std::set<std::uint32_t> changed;
    for (std::size_t k = 0; k < places.size(); ++k) {
        const auto file = places[k].file;
        if (read.insert(file).second && core::hash128(sites[site[k]].text.locator->text()) !=
                                            symbol.snap->files()[file]->content) {
            changed.insert(file);
        }
    }
    std::vector<bool> left(sites.size(), false);
    for (const auto k : indexer::proven_elsewhere(*symbol.snap, symbol.name, places, changed)) {
        const Site& at = sites[site[k]];
        left[site[k]] = !at.declaration && own_use(own, at.text.uri, at.span.begin) == nullptr;
    }
    leave(sites, left);
}

} // namespace ulsp::lsp::detail
