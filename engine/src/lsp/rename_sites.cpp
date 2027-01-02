#include "lsp/rename_sites.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/lsp/uri.hpp"
#include "index/mutation_safety.hpp"
#include "index/name_syntax.hpp"
#include "index/proven_elsewhere.hpp"
#include "index/taken_names.hpp"
#include "index/trusted_sites.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_refusals.hpp"

#include <algorithm>
#include <cstdint>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

void refuse_broken(Service& service, const Symbol& symbol, const FilesByUri& indexed,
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
        const auto path = uri_to_path(uri);
        const auto named = path ? core::path_to_utf8(*path) : std::string(uri);
        if (const auto blocker = indexer::rename_targets(
                *language, named, sites.front()->text.locator->text(), bytes, edition, stop)) {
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

namespace {

/// For taken_at_sites().
class AtSites {
public:
    AtSites(Service& service, Places& places, const Symbol& symbol, const std::string& new_name,
            const std::vector<Unsaved>& documents, std::stop_token stop)
        : service_(service), places_(places), symbol_(symbol), name_(new_name),
          documents_(documents), stop_(std::move(stop)) {}

    NameTaken find(const indexer::NameFamily& family, const FilesByUri& files,
                   const std::vector<Site>& sites) {
        std::string own; // the document that all see it in by its bare name
        if (const auto at = place(places_, symbol_, stop_);
            at && at->facts != nullptr && at->def != kNone) {
            const auto& defs = at->facts->defs;
            runs_ = analysis::extract::callable(defs.kind[at->def]);
            own = defs.parent[at->def] == kNone ? at->text.uri : own;
        }
        std::map<std::string_view, std::vector<std::uint32_t>> others;
        std::vector<Site> told;
        for (const Site& site : sites) {
            const auto file = files.find(site.text.uri);
            if (file != files.end() && !shown_otherwise(documents_, file->second)) {
                told.push_back(site);
            } else {
                others[site.text.uri].push_back(site.span.begin);
            }
        }
        for (const auto& [uri, begins] : others) {
            in_text(service_.documents().view(uri), begins, uri == own);
        }
        if (symbol_.snap && symbol_.row != kNoRow) {
            by_index(family, indexed_places(files, symbol_, told).places, others);
        }
        return std::move(out_);
    }

private:
    void in_text(const ViewPtr& view, const std::vector<std::uint32_t>& sites, bool all_see) {
        if (view->language() == nullptr || !indexer::has_word(view->text(), name_)) {
            return;
        }
        const auto text = places_.doc(view);
        if (const auto ways = in_the_way(*view, sites, name_, all_see, runs_, stop_)) {
            for (const auto at : *ways) {
                out_.lines.insert(line_in(text, at));
            }
        } else { // nobody can tell
            out_.lines.insert(line_in(text, static_cast<std::uint32_t>(view->text().find(name_))));
        }
    }

    void by_index(const indexer::NameFamily& family, const std::vector<indexer::SitePlace>& at,
                  const auto& read) {
        const auto& snap = *symbol_.snap;
        const auto found = indexer::taken_names(snap, family.nodes.front(), at, name_,
                                                name_scan(service_, symbol_, 0, stop_),
                                                std::span(family.nodes).subspan(1));
        for (const auto& use : found.declared) {
            if (const auto text = places_.file(*symbol_.folder, snap.files()[use.file]->path)) {
                out_.lines.insert(line_in(*text, use.begin));
            }
        }
        for (const auto& each : found.elsewhere) {
            Symbol other =
                symbol_for_row(service_, symbol_.folder, symbol_.snap, each.row, true, stop_);
            if (each.one && (!other.view || other.def != kNone)) {
                out_.elsewhere.push_back(std::move(other));
            }
        }
        std::string unread;
        for (const auto file : found.unread) {
            const auto& path = snap.files()[file]->path;
            const auto uri = service_.uri_for(*symbol_.folder, path);
            if (!shown_otherwise(documents_, file)) {
                unread += (unread.empty() ? "" : ", ") + path;
            } else if (!read.contains(uri)) { // it sees the renamed one, and names it nowhere
                in_text(service_.documents().view(uri), {}, true);
            }
        }
        if (!unread.empty() && out_.lines.empty()) {
            refuse("rename of `" + symbol_.name + "` refused: what `" + name_ +
                       "` means could not be read in " + unread + "; nothing was changed",
                   "ask again, or choose another name");
        }
    }

    Service& service_;
    Places& places_;
    const Symbol& symbol_;
    const std::string& name_;
    const std::vector<Unsaved>& documents_;
    std::stop_token stop_;
    bool runs_ = false;
    NameTaken out_;
};

} // namespace

NameTaken taken_at_sites(Service& service, Places& places, const Symbol& symbol,
                         const indexer::NameFamily& family, const FilesByUri& files,
                         const std::vector<Site>& sites, const std::vector<Unsaved>& documents,
                         const std::string& new_name, const std::stop_token& stop) {
    return AtSites(service, places, symbol, new_name, documents, stop).find(family, files, sites);
}

} // namespace ulsp::lsp::detail
