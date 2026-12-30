#include "lsp/unsaved.hpp"

#include "lsp/members.hpp"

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

/// What the index has of a symbol in a file, for told().
class Sites {
public:
    explicit Sites(std::span<const indexer::ReferenceSite> sites) {
        for (const auto& site : sites) {
            proven_.emplace(site.begin, site.certain);
        }
    }

    /// Of a reference that is as `were` were.
    Told told(const Compared::Alike& were) const {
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
/// what the text leaves open is proven too. Where it proves none, the member of the name that the
/// value has which it stands behind; and where it leaves out all, whatever else has the name is a
/// guess.
void hold(Asked& ask, const Cursor& cursor, bool alone, std::vector<Symbol>& found) {
    std::vector<Symbol> kept;
    std::set<Row> others;
    const Context& ctx = ask.ctx;
    if (ctx.file && !found.empty()) {
        const std::array place{indexer::SitePlace{*ctx.file, cursor.begin, false}};
        std::vector<indexer::SymbolPlaces> asked;
        asked.reserve(found.size());
        for (const Symbol& each : found) {
            asked.push_back({ctx.snap->row_node(each.row), place});
        }
        const auto meanings = indexer::site_meanings(
            *ctx.snap, asked, name_scan(ask.service, found.front(), 0, ask.stop));
        for (std::size_t i = 0; i < found.size(); ++i) {
            if (meanings[i].front() == indexer::SiteMeaning::other) {
                others.insert(found[i].row);
                continue;
            }
            found[i].certain = alone || meanings[i].front() == indexer::SiteMeaning::subject;
            found[i].namesake = !found[i].certain;
            kept.push_back(std::move(found[i]));
        }
    }
    if (!ask.indexed && std::ranges::none_of(kept, &Symbol::certain)) {
        if (auto member = member_meant(ask, cursor)) {
            found = {std::move(*member)};
            return;
        }
    }
    if (kept.empty()) {
        // A common name can have thousands of same-family rows: stop at the cap
        // instead of resolving every one of them.
        for_same_name_rows(*ctx.snap, cursor.name, ask.facts.language, [&](Row row) {
            if (!others.contains(row)) {
                kept.push_back(
                    symbol_for_row(ask.service, ctx.folder, ctx.snap, row, false, ask.stop));
                kept.back().namesake = true;
            }
            return kept.size() < kMaxGuesses;
        });
        std::erase_if(
            kept, [&](const Symbol& s) { return out_of_sight(s, *ask.view, cursor, ask.stop); });
    }
    found = std::move(kept);
}

} // namespace

Compared::Compared(indexer::RecordPtr record, const FileFacts& buffer)
    : record_(std::move(record)), buffer_(buffer), before_(record_->extracted->facts()),
      now_(buffer) {
    const FileFacts& indexed = record_->extracted->facts();
    const WrittenNames used = names_used(indexed);
    WrittenNames known;
    for (const auto def : indexed.defs.qualified_name) {
        known.insert(indexed.str(def));
    }
    const Said before = said_by(indexed, used, known);
    const Said now = said_by(buffer, used, known);
    same_names_ = before.of_names == now.of_names && std::ranges::includes(now.whole, before.whole);
}

const Compared::Alike* Compared::as(std::uint32_t ref) const {
    if (!same_names_) {
        return nullptr;
    }
    const Named& those = named(buffer_.written(ref));
    const auto known = those.as.find(ref);
    return known == those.as.end() ? nullptr : known->second;
}

const Compared::Named& Compared::named(std::string_view name) const {
    const std::scoped_lock lock(mutex_);
    const auto [known, fresh] = named_.try_emplace(name);
    Named& out = known->second;
    if (fresh) {
        const auto& refs = record_->extracted->facts().refs;
        before_.each(name, [&](std::uint32_t ref, const std::string& look) {
            out.looks[look].push_back(refs.range[ref].bytes.begin);
        });
        now_.each(name, [&](std::uint32_t ref, const std::string& look) {
            if (const auto were = out.looks.find(look); were != out.looks.end()) {
                out.as.emplace(ref, &were->second);
            }
        });
    }
    return out;
}

std::shared_ptr<const Compared>
DocView::compared(const std::shared_ptr<const indexer::FileRecord>& record,
                  const std::stop_token& stop) const {
    const FileFacts& buffer = facts(stop);
    const std::scoped_lock lock(compared_mutex_);
    if (compared_ == nullptr || compared_->record() != record) {
        compared_ = std::make_shared<const Compared>(record, buffer);
    }
    return compared_;
}

std::vector<LiveUse> live_uses(Service& service, const Symbol& symbol, std::uint32_t file,
                               const DocView& view, std::span<const indexer::ReferenceSite> sites,
                               const std::stop_token& stop) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const FileFacts& live = view.facts(stop);
    const auto compared = view.compared(snap.files()[file], stop);
    const Sites its(sites);
    std::map<const Compared::Alike*, Told> told; // each once, whatever number is alike
    std::vector<LiveUse> uses;
    std::vector<indexer::SitePlace> untold;
    std::vector<std::size_t> at; // each one's index among the uses
    for (std::uint32_t r = 0; r < live.refs.size(); ++r) {
        if (live.refs.keyword_owner(r) != nullptr || live.written(r) != symbol.name) {
            continue;
        }
        const auto* const were = compared->as(r);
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
        uses[at[i]].open = !uses[at[i]].certain;
        if (meanings[i] == indexer::SiteMeaning::other) {
            uses.erase(uses.begin() + static_cast<std::ptrdiff_t>(at[i]));
        }
    }
    return uses;
}

void hold_to_text(Asked& ask, const Cursor& cursor, std::uint32_t source,
                  std::vector<Symbol>& found) {
    if (found.empty() || ask.record == nullptr) {
        return;
    }
    const Compared::Alike here{ask.facts.refs.range[cursor.index].bytes.begin};
    const Compared::Alike* were = &here;
    std::shared_ptr<const Compared> compared;
    if (!ask.indexed) {
        compared = ask.view->compared(ask.record, ask.stop);
        were = compared->as(cursor.index);
    }
    if (were == nullptr) {
        hold(ask, cursor, false, found);
        return;
    }
    if (found.size() == 1) {
        return;
    }
    // The edges are of all that `source` writes: which of them is of this place?
    const indexer::IndexSnapshot& snap = *ask.ctx.snap;
    std::vector<Symbol> kept;
    for (const Symbol& each : found) {
        const auto twins = snap.graph().entity(snap.row_node(each.row));
        const auto sites = indexer::sites_between(
            snap, source, twins, cursor.name,
            each.certain ? indexer::EdgeProof::proven : indexer::EdgeProof::guess, {}, &ask.read());
        const auto told = Sites(sites).told(*were);
        if (told != Told::another) {
            kept.push_back(each);
            kept.back().certain = told == Told::proven;
        }
    }
    if (!kept.empty()) {
        found = std::move(kept);
    }
}

void hold_in_sight(Asked& ask, const Cursor& cursor, std::vector<Symbol>& found) {
    const Context& ctx = ask.ctx;
    const bool indexed = ctx.file && std::ranges::find(found, kNoRow, &Symbol::row) == found.end();
    if (!ctx.snap || (!found.empty() && (cursor.kind != Cursor::Kind::reference || !indexed))) {
        return; // nothing says more of it
    }
    const bool alone = !found.empty() && ask.facts.refs.receiver[cursor.index].length == 0;
    hold(ask, cursor, alone, found);
}

} // namespace ulsp::lsp::detail
