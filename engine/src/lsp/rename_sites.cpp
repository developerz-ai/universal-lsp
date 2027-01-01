#include "lsp/rename_sites.hpp"

#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/lsp/uri.hpp"
#include "index/mutation_safety.hpp"
#include "index/proven_elsewhere.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_refusals.hpp"

#include <ranges>
#include <set>

namespace ulsp::lsp::detail {

std::string source_path(std::string_view uri) {
    const auto path = uri_to_path(uri);
    return path ? core::path_to_utf8(*path) : std::string(uri);
}

void validate_rename_edits(Service& service, const Symbol& symbol, const FilesByUri& indexed,
                           std::vector<Edit>& edits, const std::stop_token& stop) {
    std::map<std::string_view, std::vector<Edit*>> planned;
    for (auto& e : edits) {
        planned[e.text.uri].push_back(&e);
    }
    for (const auto& [uri, sites] : planned) {
        const auto doc = service.documents().find(uri);
        const auto index = indexed.find(uri);
        const auto* language = doc ? doc->language() : nullptr;
        if (!language && index != indexed.end()) {
            language =
                symbol.snap->languages().find(symbol.snap->files()[index->second]->language());
        }
        if (!language) {
            continue;
        }
        std::vector<edit::TextEdit> bytes;
        for (auto* site : sites) {
            site->span =
                indexer::rename_span(language->id(), site->text.locator->text(), site->span);
            bytes.push_back({site->span.begin, site->span.end, site->replacement});
        }
        auto edition = indexer::rename_edition(
            symbol.snap.get(), language->id(),
            index == indexed.end() ? std::nullopt : std::optional(index->second));
        if (language->id() == "rust" && index == indexed.end() && doc) {
            const auto owned = context_of(service, *doc, stop);
            edition = indexer::rename_edition(owned.snap.get(), language->id(), owned.file);
        }
        if (const auto blocker = indexer::rename_targets(*language, source_path(uri),
                                                         sites.front()->text.locator->text(), bytes,
                                                         edition, stop)) {
            refuse(blocker->message(), "choose a name valid at every edit site");
        }
    }
}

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
    const auto scan = name_scan(service, symbols.front(), 0, stop);
    const auto meanings = indexer::site_meanings(snap, asked, scan);
    for (std::size_t s = 0; s < symbols.size(); ++s) {
        std::vector<indexer::ReferenceSite> places;
        for (const auto& [file, begin, certain] : indexed[s].places) {
            const auto end = begin + static_cast<std::uint32_t>(symbols[s].name.size());
            places.push_back({.file = file, .begin = begin, .end = end, .certain = certain});
        }
        const auto renamed = indexer::by_another_name(snap, asked[s].node, places, scan);
        for (std::size_t k = indexed[s].site.size(); k-- > 0;) {
            const auto at = sites[s].begin() + static_cast<std::ptrdiff_t>(indexed[s].site[k]);
            if (at->declaration ||
                (s == 0 && own_use(own, at->text.uri, at->span.begin) != nullptr)) {
                continue;
            }
            if (meanings[s][k] == indexer::SiteMeaning::other || renamed[k]) {
                sites[s].erase(at);
            } else if (meanings[s][k] != indexer::SiteMeaning::listed) {
                at->certain = meanings[s][k] == indexer::SiteMeaning::subject;
            }
        }
    }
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
    auto elsewhere = indexer::proven_elsewhere(*symbol.snap, symbol.name, places, changed);
    for (const auto k : std::views::reverse(elsewhere)) {
        const auto at = sites.begin() + static_cast<std::ptrdiff_t>(site[k]);
        if (!at->declaration && own_use(own, at->text.uri, at->span.begin) == nullptr) {
            sites.erase(at);
        }
    }
}

} // namespace ulsp::lsp::detail
