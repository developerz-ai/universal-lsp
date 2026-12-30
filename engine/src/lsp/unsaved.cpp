#include "lsp/unsaved.hpp"

#include "lsp/looks.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

/// What the index says of one reference of a buffer that is as it was.
enum class Told : std::uint8_t {
    another, // it means another symbol than the one asked about
    guess,
    proven,
};

/// Of the references of a buffer that write one name. Each means what those of the indexed text did
/// that stood in the same definition and were written the same way, on a value of the same type,
/// below the same statements that say what the name is; and that only while the names which the
/// file wrote come from where they did: its imports, its own definitions, their types and their
/// bases.
class Unsaved {
public:
    /// Where references of the indexed text begin that are all written alike.
    using Alike = std::vector<std::uint32_t>;

    Unsaved(const FileFacts& indexed, const FileFacts& buffer, std::string_view name);

    /// Those that were as reference `ref` of the buffer is; null: it is new, it is written in
    /// another way, or what it goes by is another.
    const Alike* as(std::uint32_t ref) const {
        const auto known = as_.find(ref);
        return known == as_.end() ? nullptr : known->second;
    }

private:
    std::map<std::string, Alike> looks_; // of the indexed text
    std::map<std::uint32_t, const Alike*> as_;
};

Unsaved::Unsaved(const FileFacts& indexed, const FileFacts& buffer, std::string_view name) {
    Looks(indexed).each(name, [&](std::uint32_t ref, const std::string& look) {
        looks_[look].push_back(indexed.refs.range[ref].bytes.begin);
    });
    if (looks_.empty()) {
        return;
    }
    const WrittenNames used = names_used(indexed);
    WrittenNames known;
    for (const auto def : indexed.defs.qualified_name) {
        known.insert(indexed.str(def));
    }
    const Said before = said_by(indexed, used, known);
    const Said now = said_by(buffer, used, known);
    if (before.of_names != now.of_names || !std::ranges::includes(now.whole, before.whole)) {
        return;
    }
    Looks(buffer).each(name, [&](std::uint32_t ref, const std::string& look) {
        if (const auto were = looks_.find(look); were != looks_.end()) {
            as_.emplace(ref, &were->second);
        }
    });
}

/// What the index has of a symbol in a file, for told().
class Sites {
public:
    explicit Sites(std::span<const indexer::ReferenceSite> sites) {
        for (const auto& site : sites) {
            proven_.emplace(site.begin, site.certain);
        }
    }

    /// Of a reference that is as `were` were.
    Told told(const Unsaved::Alike& were) const {
        std::optional<Told> all;
        for (const auto begin : were) {
            const auto site = proven_.find(begin);
            const auto one = site == proven_.end() ? Told::another
                             : site->second        ? Told::proven
                                                   : Told::guess;
            if (all.value_or(one) != one) {
                return Told::guess;
            }
            all = one;
        }
        return all.value_or(Told::another);
    }

private:
    std::map<std::uint32_t, bool> proven_; // by where it begins
};

/// Of `found`, rows of the index, what the reference at `cursor` may mean by its text. `alone`:
/// what the text leaves open is proven too. Where it leaves out all, whatever else has the name is
/// a guess.
void hold(Service& service, const Context& ctx, const DocView& view, const Cursor& cursor,
          const std::stop_token& stop, bool alone, std::vector<Symbol>& found) {
    std::vector<Symbol> kept;
    std::set<Row> others;
    if (ctx.file && !found.empty()) {
        const std::array place{indexer::SitePlace{*ctx.file, cursor.begin, false}};
        std::vector<indexer::SymbolPlaces> asked;
        asked.reserve(found.size());
        for (const Symbol& each : found) {
            asked.push_back({ctx.snap->row_node(each.row), place});
        }
        const auto meanings =
            indexer::site_meanings(*ctx.snap, asked, name_scan(service, found.front(), 0, stop));
        for (std::size_t i = 0; i < found.size(); ++i) {
            if (meanings[i].front() == indexer::SiteMeaning::other) {
                others.insert(found[i].row);
                continue;
            }
            found[i].certain = alone || meanings[i].front() == indexer::SiteMeaning::subject;
            kept.push_back(std::move(found[i]));
        }
    }
    if (kept.empty()) {
        // A common name can have thousands of same-family rows: stop at the cap
        // instead of resolving every one of them.
        for_same_name_rows(*ctx.snap, cursor.name, view.facts(stop).language, [&](Row row) {
            if (!others.contains(row)) {
                kept.push_back(symbol_for_row(service, ctx.folder, ctx.snap, row, false, stop));
            }
            return kept.size() < kMaxGuesses;
        });
    }
    found = std::move(kept);
}

} // namespace

std::vector<LiveUse> live_uses(Service& service, const Symbol& symbol, std::uint32_t file,
                               const DocView& view, std::span<const indexer::ReferenceSite> sites,
                               const std::stop_token& stop) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const FileFacts& live = view.facts(stop);
    const Unsaved unsaved(snap.files()[file]->extracted->facts(), live, symbol.name);
    const Sites its(sites);
    std::map<const Unsaved::Alike*, Told> told; // each once, whatever number is alike
    std::vector<LiveUse> uses;
    std::vector<indexer::SitePlace> untold;
    std::vector<std::size_t> at; // each one's index among the uses
    for (std::uint32_t r = 0; r < live.refs.size(); ++r) {
        if (live.refs.keyword_owner(r) != nullptr || live.written(r) != symbol.name) {
            continue;
        }
        const auto* const were = unsaved.as(r);
        if (were != nullptr && !told.contains(were)) {
            told.emplace(were, its.told(*were));
        }
        if (were != nullptr && told.at(were) == Told::another) {
            continue;
        }
        if (were == nullptr) {
            const auto name = identifier_in(view.text(), live.refs.range[r].bytes, symbol.name);
            untold.push_back({file, name.begin, false});
            at.push_back(uses.size());
        }
        uses.push_back({r, were != nullptr && told.at(were) == Told::proven});
    }
    if (untold.empty()) {
        return uses;
    }
    const auto meanings = indexer::site_meanings(snap, snap.row_node(symbol.row), untold,
                                                 name_scan(service, symbol, 0, stop));
    for (std::size_t i = untold.size(); i-- > 0;) {
        uses[at[i]].certain = meanings[i] == indexer::SiteMeaning::subject;
        if (meanings[i] == indexer::SiteMeaning::other) {
            uses.erase(uses.begin() + static_cast<std::ptrdiff_t>(at[i]));
        }
    }
    return uses;
}

void hold_to_text(Service& service, const Context& ctx, const DocView& view, const Cursor& cursor,
                  std::uint32_t source, const std::stop_token& stop, std::vector<Symbol>& found) {
    if (found.empty() || !ctx.file) {
        return;
    }
    const indexer::IndexSnapshot& snap = *ctx.snap;
    const auto& record = *snap.files()[*ctx.file];
    if (record.is_config()) {
        return;
    }
    const Unsaved unsaved(record.extracted->facts(), view.facts(stop), cursor.name);
    const auto* const were = unsaved.as(cursor.index);
    if (were == nullptr) {
        hold(service, ctx, view, cursor, stop, false, found);
        return;
    }
    if (found.size() == 1) {
        return;
    }
    // The edges are of all that `source` writes: which of them is of this place?
    std::vector<Symbol> kept;
    for (const Symbol& each : found) {
        const auto twins = snap.graph().entity(snap.row_node(each.row));
        const auto sites = indexer::sites_between(snap, source, twins, cursor.name,
                                                  each.certain ? indexer::EdgeProof::proven
                                                               : indexer::EdgeProof::guess);
        const auto here = Sites(sites).told(*were);
        if (here != Told::another) {
            kept.push_back(each);
            kept.back().certain = here == Told::proven;
        }
    }
    if (!kept.empty()) {
        found = std::move(kept);
    }
}

void hold_in_sight(Service& service, const Context& ctx, const DocView& view, const Cursor& cursor,
                   const std::stop_token& stop, std::vector<Symbol>& found) {
    const bool indexed = ctx.file && std::ranges::find(found, kNoRow, &Symbol::row) == found.end();
    if (!ctx.snap || (!found.empty() && (cursor.kind != Cursor::Kind::reference || !indexed))) {
        return; // nothing says more of it
    }
    const bool alone = !found.empty() && view.facts(stop).refs.receiver[cursor.index].length == 0;
    hold(service, ctx, view, cursor, stop, alone, found);
}

} // namespace ulsp::lsp::detail
