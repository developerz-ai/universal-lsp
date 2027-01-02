#include "lsp/unsaved.hpp"

#include "index/name_syntax.hpp"
#include "lsp/compared.hpp"
#include "lsp/ends.hpp"
#include "lsp/in_sight.hpp"
#include "lsp/members.hpp"
#include "lsp/other_names.hpp"
#include "lsp/owners.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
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
            if (site.shared) {
                shared_.insert(site.begin);
            }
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

    /// Whether another place of its code is proven, and of one that is as `were` were only the text
    /// says what it means: `this.exists = file.exists()`.
    bool of_the_text(const Compared::Alike& were) const {
        return std::ranges::all_of(were, [&](auto begin) { return shared_.contains(begin); });
    }

    /// Whether the index has each for a guess, and no proof beside it in its code.
    bool guesses(const Compared::Alike& were) const {
        return std::ranges::all_of(were, [&](auto begin) {
            const auto site = proven_.find(begin);
            return site != proven_.end() && !site->second && !shared_.contains(begin);
        });
    }

private:
    std::map<std::uint32_t, bool> proven_; // by where it begins
    std::set<std::uint32_t> shared_;       // indexer::ReferenceSite::shared
};

} // namespace

std::vector<Symbol> proven_by_text(const Asked& ask, const Cursor& cursor) {
    constexpr std::size_t kFew = 8;
    std::vector<Symbol> out;
    if (!ask.ctx.file || ask.indexed) {
        return out;
    }
    const auto& snap = *ask.ctx.snap;
    std::vector<Row> rows;
    for_same_name_rows(snap, cursor.name, ask.facts.language, [&](Row row) {
        rows.push_back(row);
        return rows.size() <= kFew;
    });
    if (rows.empty() || rows.size() > kFew) {
        return out;
    }
    const std::array place{indexer::SitePlace{*ask.ctx.file, cursor.begin, false}};
    std::vector<indexer::SymbolPlaces> asked;
    asked.reserve(rows.size());
    for (const Row row : rows) {
        asked.push_back({snap.row_node(row), place});
    }
    const Symbol first =
        symbol_for_row(ask.service, ask.ctx.folder, ask.ctx.snap, rows.front(), true, ask.stop);
    const auto meanings =
        indexer::site_meanings(snap, asked, name_scan(ask.service, first, 0, ask.stop));
    for (std::size_t i = 0; i < rows.size(); ++i) {
        Symbol each =
            symbol_for_row(ask.service, ask.ctx.folder, ask.ctx.snap, rows[i], true, ask.stop);
        if (meanings[i].front() == indexer::SiteMeaning::subject &&
            std::ranges::none_of(
                out, [&](const Symbol& other) { return same_definition(other, each); })) {
            out.push_back(std::move(each));
        }
    }
    return out;
}

void add_namesakes(Asked& ask, const Cursor& cursor, const std::set<Row>& but,
                   std::vector<Symbol>& out) {
    // A common name can have thousands of same-family rows: stop at the cap
    // instead of resolving every one of them.
    for_same_name_rows(*ask.ctx.snap, cursor.name, ask.facts.language, [&](Row row) {
        if (!but.contains(row)) {
            out.push_back(
                symbol_for_row(ask.service, ask.ctx.folder, ask.ctx.snap, row, false, ask.stop));
            out.back().namesake = true;
        }
        return out.size() < kMaxGuesses;
    });
    std::erase_if(out,
                  [&](const Symbol& s) { return out_of_sight(s, *ask.view, cursor, ask.stop); });
}

namespace {

/// Whether a type of the document has a member called `name` that the index has not: what that says
/// of `this.open()` is of the one above it.
bool typed_anew(const Asked& ask, std::string_view name) {
    return !ask.indexed &&
           std::ranges::any_of(ask.view->declared(ask.stop).called(name), [&](std::uint32_t def) {
               return analysis::extract::is_member(ask.facts, def) && ask.row(def) == kNoRow;
           });
}

/// The member that the text gives what the reference at `cursor` is called on, where the index has
/// not got that one. It is of the type that the text says, and nobody has looked.
std::optional<Symbol> new_member(Asked& ask, const Cursor& cursor) {
    auto member = member_meant(ask, cursor);
    if (!member || member->symbol.row != kNoRow) {
        return std::nullopt;
    }
    member->symbol.certain = false;
    return std::move(member->symbol);
}

/// What the place at `cursor` of the indexed `file` means to each of `found`, by its text.
std::vector<std::vector<indexer::SiteMeaning>> meanings_of(const Asked& ask, std::uint32_t file,
                                                           const Cursor& cursor,
                                                           const std::vector<Symbol>& found) {
    const std::array place{indexer::SitePlace{file, cursor.begin, false}};
    std::vector<indexer::SymbolPlaces> asked;
    asked.reserve(found.size());
    for (const Symbol& each : found) {
        asked.push_back({ask.ctx.snap->row_node(each.row), place});
    }
    return indexer::site_meanings(*ask.ctx.snap, asked,
                                  name_scan(ask.service, found.front(), 0, ask.stop));
}

/// `@spec cut(integer)` is said of `cut/1` and not of `cut/2`, and no reference.
void hold_to_arity(const Asked& ask, std::uint32_t file, const Cursor& cursor,
                   std::vector<Symbol>& found) {
    const auto meanings = meanings_of(ask, file, cursor, found);
    const auto another = [](const auto& each) {
        return each.front() == indexer::SiteMeaning::other;
    };
    if (!std::ranges::all_of(meanings, another)) {
        std::size_t each = 0;
        std::erase_if(found, [&](const Symbol&) { return another(meanings[each++]); });
    }
}

/// Of `found`, rows of the index, what the reference at `cursor` may mean by its text. `alone`:
/// what the text leaves open is proven too. Where it proves none, the member of the name that the
/// value has which it stands behind; and where it leaves out all, whatever else has the name is a
/// guess.
void hold(Asked& ask, const Cursor& cursor, bool alone, std::vector<Symbol>& found) {
    std::vector<Symbol> kept;
    std::set<Row> others;
    const Context& ctx = ask.ctx;
    if (auto type = type_in_a_string(ask, cursor); type && !type->empty()) {
        found = std::move(*type);
        return;
    }
    if (auto member = typed_anew(ask, cursor.name) ? new_member(ask, cursor) : std::nullopt) {
        found = {std::move(*member)};
        return;
    }
    if (auto proven = found.empty() ? proven_by_text(ask, cursor) : std::vector<Symbol>{};
        !proven.empty()) {
        found = std::move(proven);
        return;
    }
    if (ctx.file && !found.empty()) {
        const auto meanings = meanings_of(ask, *ctx.file, cursor, found);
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
        auto member = cursor.kind == Cursor::Kind::reference &&
                              ask.facts.refs.receiver[cursor.index].length != 0
                          ? member_meant(ask, cursor)
                          : std::nullopt;
        if (member) {
            found = {std::move(member->symbol)};
            found.front().certain = false; // so the type says; the index has not looked
            return;
        }
    }
    if (kept.empty()) {
        add_namesakes(ask, cursor, others, kept);
    }
    found = std::move(kept);
}

} // namespace

/// The whole of what reference `ref` writes: `shop.Till`.
static std::string path_of(const FileFacts& facts, std::uint32_t ref) {
    const std::string on(facts.str(facts.refs.receiver[ref]));
    return (on.empty() ? on : on + ".") + std::string(facts.written(ref));
}

std::optional<std::vector<Symbol>> type_in_a_string(Asked& ask, const Cursor& cursor) {
    if (cursor.kind != Cursor::Kind::reference || !in_a_string(ask.view->tree(), cursor.begin)) {
        return std::nullopt;
    }
    std::vector<Symbol> out;
    Owners owners(ask.service, ask.view, ask.ctx, ask.stop);
    if (const auto type = owners.named(path_of(ask.facts, cursor.index), owners.here())) {
        out.push_back(owners.symbol(*type));
    }
    return out;
}

namespace {

/// What the text of a buffer says of the references that the index does not place.
class ByText {
public:
    ByText(Asked& ask, const Symbol& symbol) : ask_(ask), symbol_(symbol) {}

    /// Whether `ref` means the symbol; `left_out`: to the index it does not. nullopt: nobody says.
    std::optional<bool> operator()(std::uint32_t ref, bool left_out) {
        const auto cursor = ask_.cursor(ref, symbol_.name);
        if (in_a_string(ask_.view->tree(), cursor.begin)) {
            return names_it(path_of(ask_.facts, ref));
        }
        if (left_out && new_types().empty()) {
            return false;
        }
        const auto member = member_meant(ask_, cursor);
        if (member && same_definition(member->symbol, symbol_) &&
            (!left_out || member->of_new_type)) {
            return true;
        }
        if (member && member->symbol.row == kNoRow) {
            return false; // that one's, and to the index, which has not got it, anybody's
        }
        const auto& refs = ask_.facts.refs;
        if (left_out) {
            // Of a type that the index has not, which nothing here has found: it cannot tell.
            const auto type = ask_.facts.str(refs.receiver_type[ref]);
            const bool unknown =
                !member && std::ranges::any_of(new_types(), [&](const std::string& name) {
                    return indexer::has_word(type, name);
                });
            return unknown ? std::nullopt : std::optional(false);
        }
        if (refs.receiver[ref].length != 0) {
            return std::nullopt;
        }
        const auto jump = reaches(ask_, cursor, symbol_);
        return jump == Reaches::it        ? std::optional(true)
               : jump == Reaches::another ? std::optional(false)
                                          : std::nullopt;
    }

private:
    /// Whether the type that a string names by `path` is the symbol; nullopt: nobody knows it.
    /// Asked once for each path, for it goes through the file.
    std::optional<bool> names_it(const std::string& path) {
        const auto [known, fresh] = names_it_.try_emplace(path);
        if (fresh) {
            Owners owners(ask_.service, ask_.view, ask_.ctx, ask_.stop);
            if (const auto type = owners.named(path, owners.here())) {
                known->second = same_definition(owners.symbol(*type), symbol_);
            }
        }
        return known->second;
    }

    using Names = std::set<std::string, std::less<>>;

    const Names& new_types() {
        if (new_types_ == nullptr) {
            new_types_ = std::make_unique<const Names>(detail::new_types(ask_));
        }
        return *new_types_;
    }

    Asked& ask_;
    const Symbol& symbol_;
    std::unique_ptr<const Names> new_types_;
    std::map<std::string, std::optional<bool>> names_it_; // by path
};

} // namespace

std::vector<LiveUse> live_uses(Asked& ask, const Symbol& symbol,
                               std::span<const indexer::ReferenceSite> sites) {
    if (!ask.ctx.file) {
        return {}; // unsaved_uses() has those of a document that the index has not
    }
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const FileFacts& live = ask.facts;
    const auto compared = ask.view->compared(snap.files()[*ask.ctx.file], ask.stop);
    const Sites its(sites);
    std::map<const Compared::Alike*, Told> told; // each once, whatever number is alike
    std::map<const Compared::Alike*, bool> guesses;
    std::vector<LiveUse> uses;
    std::vector<indexer::SitePlace> untold;
    std::vector<std::size_t> at;   // each one's index among the uses
    std::set<std::size_t> edged;   // those of `untold` that the index has an edge for
    std::set<std::size_t> guessed; // and those that it guessed, which say less than they look like
    for (std::uint32_t r = 0; r < live.refs.size(); ++r) {
        if (live.refs.keyword_owner(r) != nullptr || !writes(live, r, symbol.name)) {
            continue;
        }
        const auto* const were = compared->as(r);
        if (were != nullptr && !told.contains(were)) {
            told.emplace(were, its.told(*were));
        }
        if (were != nullptr && ask.overloaded_anew(r) &&
            (told.at(were) != Told::another || ask.brings(symbol))) {
            uses.push_back({.ref = r, .certain = false, .open = true, .overloaded = true});
            continue;
        }
        if (were != nullptr && told.at(were) == Told::another) {
            continue;
        }
        const bool asked =
            were != nullptr && told.at(were) == Told::guess && its.of_the_text(*were);
        if (were == nullptr || asked) {
            const auto* like = !asked && compared->same_names() ? compared->written_as(r) : nullptr;
            if (asked) {
                edged.insert(untold.size());
            } else if (like != nullptr) {
                const auto [known, fresh] = guesses.try_emplace(like, false);
                known->second = fresh ? its.guesses(*like) : known->second;
                if (known->second) {
                    guessed.insert(untold.size());
                }
            }
            untold.push_back({*ask.ctx.file, ask.cursor(r).begin, false});
            at.push_back(uses.size());
        }
        uses.push_back({r, were != nullptr && told.at(were) == Told::proven});
    }
    if (untold.empty()) {
        return uses;
    }
    const auto meanings = indexer::site_meanings(snap, snap.row_node(symbol.row), untold,
                                                 name_scan(ask.service, symbol, 0, ask.stop));
    ByText by_text(ask, symbol);
    const bool anew = typed_anew(ask, symbol.name);
    std::vector<bool> anothers(uses.size(), false);
    for (std::size_t i = 0; i < untold.size(); ++i) {
        LiveUse& use = uses[at[i]];
        const bool left_out = meanings[i] == indexer::SiteMeaning::other;
        const bool subject = meanings[i] == indexer::SiteMeaning::subject &&
                             !(anew && new_member(ask, ask.cursor(use.ref)));
        if (edged.contains(i)) { // as indexer::settled_sites() has it of a text that is as it was
            use.certain = subject;
            anothers[at[i]] = left_out;
            continue;
        }
        const auto said = subject ? std::optional(true) : by_text(use.ref, left_out);
        // `(' '):open()`: it is as good a guess as it was.
        const bool guess = guessed.contains(i);
        use.certain = said.value_or(false);
        use.open = !said && !guess;
        use.by_text = use.certain && !subject;
        anothers[at[i]] = said == false && !guess;
    }
    std::size_t each = 0;
    std::erase_if(uses, [&](const LiveUse&) { return anothers[each++]; });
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
    // The edges are of all that `source` writes: is that to `each` of these places?
    const indexer::IndexSnapshot& snap = *ask.ctx.snap;
    const auto told_of = [&](const Symbol& each, const Compared::Alike& places) {
        const auto twins = snap.graph().entity(snap.row_node(each.row));
        const auto sites = indexer::sites_between(
            snap, source, twins, cursor.name,
            each.certain ? indexer::EdgeProof::proven : indexer::EdgeProof::guess, {}, &ask.read());
        return Sites(sites).told(places);
    };
    if (were == nullptr) {
        std::set<Row> guessed; // where the same was written: more than the name speaks for these
        std::vector<Symbol> before;
        const auto* like = compared->written_as(cursor.index);
        for (const Symbol& each : like == nullptr ? std::vector<Symbol>{} : found) {
            const auto told = told_of(each, *like);
            if (told == Told::guess || (told == Told::proven && compared->same_names())) {
                guessed.insert(each.row);
                before.push_back(each);
                before.back().certain = false;
            }
        }
        hold(ask, cursor, false, found);
        for (Symbol& each : found) {
            each.namesake = each.namesake && !guessed.contains(each.row);
        }
        // The text leaves them out as it did while the index guessed them.
        if (!before.empty() && compared->same_names() &&
            std::ranges::all_of(found, &Symbol::namesake)) {
            found = std::move(before);
        }
        return;
    }
    if (found.size() == 1) {
        return;
    }
    std::vector<Symbol> kept;
    for (const Symbol& each : found) {
        const auto told = told_of(each, *were);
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
    if (found.empty()) {
        if (ctx.snap) {
            hold(ask, cursor, false, found);
        }
        return;
    }
    if (!ctx.snap || !ctx.file || std::ranges::find(found, kNoRow, &Symbol::row) != found.end()) {
        hold_to_sight(ask, cursor, found);
    } else if (cursor.kind == Cursor::Kind::reference) {
        hold(ask, cursor, ask.facts.refs.receiver[cursor.index].length == 0, found);
    } else if (found.size() > 1 && analysis::extract::named_by_arity(ask.facts.language)) {
        hold_to_arity(ask, *ctx.file, cursor, found);
    }
}

void hold_to_value(Asked& ask, const Cursor& cursor, std::vector<Symbol>& found) {
    if (ask.indexed) {
        return;
    }
    found = proven_by_text(ask, cursor);
    if (auto member = found.empty() ? member_meant(ask, cursor) : std::nullopt) {
        found.push_back(std::move(member->symbol));
        found.back().certain = false; // so the type says; the index has not looked
    }
}

} // namespace ulsp::lsp::detail
