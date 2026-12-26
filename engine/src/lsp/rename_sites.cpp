#include "lsp/rename_sites.hpp"

#include "lsp/rename_refusals.hpp"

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

void settle_sites(Service& service, const FilesByUri& files, const std::vector<Symbol>& symbols,
                  const std::optional<Local>& own, std::vector<std::vector<Site>>& sites,
                  const std::stop_token& stop) {
    if (files.empty()) {
        return;
    }
    const auto& snap = *symbols.front().snap;
    std::vector<IndexedPlaces> indexed;
    for (std::size_t s = 0; s < symbols.size(); ++s) {
        indexed.push_back(indexed_places(files, symbols[s], sites[s]));
    }
    std::vector<indexer::SymbolPlaces> asked;
    for (std::size_t s = 0; s < symbols.size(); ++s) {
        asked.push_back({snap.row_node(symbols[s].row), indexed[s].places});
    }
    const auto meanings =
        indexer::site_meanings(snap, asked, name_scan(service, symbols.front(), 0, stop));
    for (std::size_t s = 0; s < symbols.size(); ++s) {
        for (std::size_t k = indexed[s].site.size(); k-- > 0;) {
            const auto at = sites[s].begin() + static_cast<std::ptrdiff_t>(indexed[s].site[k]);
            if (at->declaration ||
                (s == 0 && own_use(own, at->text.uri, at->span.begin) != nullptr)) {
                continue;
            }
            if (meanings[s][k] == indexer::SiteMeaning::other) {
                sites[s].erase(at);
            } else if (meanings[s][k] != indexer::SiteMeaning::listed) {
                at->certain = meanings[s][k] == indexer::SiteMeaning::subject;
            }
        }
    }
}

} // namespace ulsp::lsp::detail
