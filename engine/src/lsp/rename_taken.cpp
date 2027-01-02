#include "lsp/rename_taken.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/elixir_files.hpp"
#include "index/name_subject.hpp"
#include "index/seen_packages.hpp"
#include "index/side_by_side.hpp"
#include "index/taken_beside.hpp"
#include "index/type_scopes.hpp"
#include "lsp/alike_defs.hpp"
#include "lsp/asked.hpp"
#include "lsp/ends.hpp"
#include "lsp/other_names.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

/// Those in the document of `symbol`, where that or one of them is typed and not saved.
void add_typed(Service& service, const Symbol& symbol, const std::string& new_name,
               const std::stop_token& stop, Ends& out) {
    if (!symbol.view || symbol.def == kNone) {
        return;
    }
    const auto called = symbol.view->declared(stop).called(new_name);
    if (called.empty()) {
        return;
    }
    const Asked ask(service, symbol.view, stop);
    for (const auto def : called) {
        Symbol other = ask.symbol(def, true, new_name);
        if ((symbol.row == kNoRow || other.row == kNoRow) &&
            indexer::hidden_in_one_scope(ask.facts, symbol.def, def)) {
            out.add(std::move(other));
        }
    }
}

/// Whether a call of one of the two by one name may run the other, as far as their files tell: one
/// hides the other, or both take as many arguments, and which of them fits better nobody has asked.
bool may_run_the_other(const indexer::DefinedIn& a, const indexer::DefinedIn& b) {
    const auto side = indexer::side_by_side(a, b);
    constexpr unsigned most = 32; // that anybody passes
    return side == indexer::SideBySide::hidden ||
           (side == indexer::SideBySide::perhaps &&
            std::ranges::any_of(std::views::iota(0U, most), [&](unsigned passed) {
                return indexer::can_take(a, passed) && indexer::can_take(b, passed);
            }));
}

/// Whether both are members of one type, which may have a part in the file of each: `partial class
/// Till`.
bool of_one_type(const Def& a, const Def& b) {
    if (!a.owner || !b.owner) {
        return false;
    }
    if (key_of(*a.owner) == key_of(*b.owner)) {
        return true;
    }
    const auto part = [](const Def& of) {
        const auto type = of.facts->defs.parent[of.def];
        return type != kNone &&
                       (of.facts->defs.modifiers[type] & analysis::extract::modifier::partial) != 0
                   ? of.facts->str(of.facts->defs.qualified_name[type])
                   : std::string_view{};
    };
    return !part(a).empty() && part(a) == part(b) && a.facts->package == b.facts->package;
}

/// Whether both are of one package and of no type, where the code of one file has the other by its
/// bare name.
bool of_one_package(const Def& a, const Def& b,
                    const analysis::parse::LanguageRegistry& languages) {
    const auto before = [](const Def& of) { // `shop.` of `shop.load`
        const auto whole = of.qualified();
        return whole.substr(
            0,
            whole.size() - std::min<std::size_t>(whole.size(), of.facts->defs.name[of.def].length));
    };
    const auto everywhere = [](const Def& of) {
        return analysis::extract::seen_within(*of.facts, of.def).empty();
    };
    const auto sees = [&](const Def& from, const Def& of) {
        return indexer::seen_in_package(from.path, of.path, from.language(), languages) ==
               indexer::InPackage::seen;
    };
    return !a.owner && !b.owner && indexer::shares_packages(a.language()) &&
           a.language() == b.language() && a.facts->package == b.facts->package &&
           before(a) == before(b) && everywhere(a) && everywhere(b) && (sees(a, b) || sees(b, a));
}

/// The members that are renamed and the types around theirs, as the texts have them now: one of
/// those may have been typed, or may have another base than was indexed.
class Around {
public:
    Around(Service& service, Places& places, indexer::SnapshotPtr snap,
           const std::vector<Symbol>& renamed, const std::string& new_name, std::stop_token stop)
        : service_(service), places_(places), snap_(std::move(snap)), name_(new_name),
          stop_(std::move(stop)) {
        for (const Symbol& each : renamed) {
            if (auto def = def_of(service_, places_, snap_, each, stop_)) {
                renamed_.push_back(std::move(*def));
            }
        }
        for (std::size_t i = 0; i < renamed_.size(); ++i) {
            if (const auto& type = renamed_[i].owner) {
                add_line(i, *type, true);
                add_line(i, *type, false);
            }
        }
    }

    /// Whether a definition of `row` may be one that hides() is true of: no text is read for it.
    bool may_hide(Row row) const {
        const Row type = indexer::type_of_member(*snap_, row);
        return std::ranges::any_of(renamed_, typed_alone) ||
               (type != kNoRow && lines_.contains(key_of(type)));
    }

    /// Whether `symbol`, called by the new name, and one that is renamed hide one another: in types
    /// of which one is built on the other, or where the index has not got one of the two.
    bool hides(const Symbol& symbol) {
        const auto other = def_of(service_, places_, snap_, symbol, stop_);
        if (!other) {
            return false;
        }
        const auto at = other->owner ? lines_.find(key_of(*other->owner)) : lines_.end();
        if (at != lines_.end() && std::ranges::any_of(at->second, [&](const Tie& tie) {
                const Def& own = renamed_[tie.renamed];
                // One below is found before that of the base, whoever may use it.
                const Def& upper = tie.above ? *other : own;
                return tie.proven && !indexer::own_alone({upper.facts, upper.def}, name_) &&
                       one_name(own, *other);
            })) {
            return true;
        }
        return std::ranges::any_of(renamed_, [&](const Def& own) {
            // In one text add_typed() has looked, but for overloads.
            const bool left = !symbol.view || symbol.view != own.symbol.view ||
                              indexer::overloads(own.language());
            return left && (typed_alone(own) || symbol.row == kNoRow) &&
                   (of_one_type(own, *other) || of_one_package(own, *other, snap_->languages())) &&
                   one_name(own, *other);
        });
    }

    /// Whether the type of `symbol` is none that one of the renamed ones is built on, nor built on
    /// one, whatever the index says: the texts that say so no longer do. Not while one of them says
    /// a base that it had, and nothing tells what that means now.
    bool apart(const Symbol& symbol) {
        const auto other = def_of(service_, places_, snap_, symbol, stop_);
        return other && other->owner && !lines_.contains(key_of(*other->owner)) &&
               !half_told_above(*other->owner) &&
               std::ranges::none_of(renamed_, [&](const Def& own) {
                   return own.owner && half_told_above(*own.owner);
               });
    }

private:
    using Types = std::vector<Symbol>;

    /// Of a type and that of the member `renamed`.
    struct Tie {
        std::size_t renamed = 0;
        bool above = false; // it is one that that is built on
        bool proven = false;
    };

    static bool typed_alone(const Def& of) { return of.symbol.row == kNoRow; }

    static bool one_name(const Def& a, const Def& b) {
        return may_run_the_other({a.facts, a.def}, {b.facts, b.def});
    }

    EndKey key_of(Row row) const {
        return {.in = identity(*snap_), .node = snap_->graph().canonical(snap_->row_node(row))};
    }

    static EndKey key_of(const Symbol& symbol) { return detail::key_of(symbol); }

    /// What `type` is built on, or what is built on it.
    const Types& next(const Symbol& type, bool above) {
        auto& known = above ? bases_ : built_;
        const auto [at, fresh] = known.try_emplace(key_of(type));
        if (fresh) {
            at->second = above ? bases_of(service_, type, stop_) : built_on(service_, type, stop_);
        }
        return at->second;
    }

    /// The types that `type` leads to, and whether each step to them is proven.
    std::map<EndKey, bool> walk(const Symbol& type, bool above) {
        std::map<EndKey, bool> out;
        std::vector<std::pair<Symbol, bool>> open{{type, true}};
        while (!open.empty()) {
            const auto [from, sure] = std::move(open.back());
            open.pop_back();
            for (const Symbol& each : next(from, above)) {
                const bool proven = sure && each.certain;
                const auto [known, fresh] = out.try_emplace(key_of(each), proven);
                if (fresh || (proven && !known->second)) {
                    known->second = proven;
                    open.emplace_back(each, proven);
                }
            }
        }
        return out;
    }

    void add_line(std::size_t renamed, const Symbol& type, bool above) {
        for (const auto& [key, proven] : walk(type, above)) {
            lines_[key].push_back({.renamed = renamed, .above = above, .proven = proven});
        }
    }

    /// Whether the text of `type` still says a base by the name that it had for it when it was
    /// indexed, and nothing tells what that is now, as below an import that is half typed.
    bool half_told(const Symbol& type) {
        const auto at = type.row == kNoRow ? std::nullopt : place(places_, type, stop_);
        if (!at || at->facts == nullptr || at->def == kNone) {
            return false;
        }
        std::set<std::string_view> said;
        const auto& refs = at->facts->refs;
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (refs.context[r] == analysis::extract::RefContext::inherit &&
                refs.enclosing[r] == at->def) {
                said.insert(at->facts->written(r));
            }
        }
        std::set<EndKey> told;
        for (const Symbol& base : next(type, true)) {
            told.insert(key_of(base));
            for (const auto name : names_in(*at->facts, base.name)) {
                said.erase(name);
            }
        }
        const auto& graph = snap_->graph();
        const auto& indexed = snap_->files()[snap_->row_file(type.row)]->extracted->facts();
        return std::ranges::any_of(
            graph.out(snap_->row_node(type.row)), [&](const indexer::QueryEdge& edge) {
                const Row base = graph.ref(edge.node).row;
                return type_edge(edge.kind) && base != kNoRow && !told.contains(key_of(base)) &&
                       std::ranges::any_of(
                           names_in(indexed, snap_->symbols().name(base)),
                           [&](std::string_view name) { return said.contains(name); });
            });
    }

    bool half_told_above(const Symbol& type) {
        std::set<EndKey> seen;
        std::vector<Symbol> open{type};
        while (!open.empty()) {
            const Symbol from = std::move(open.back());
            open.pop_back();
            if (!seen.insert(key_of(from)).second) {
                continue;
            }
            if (half_told(from)) {
                return true;
            }
            std::ranges::copy(next(from, true), std::back_inserter(open));
        }
        return false;
    }

    Service& service_;
    Places& places_;
    indexer::SnapshotPtr snap_;
    const std::string& name_;
    std::stop_token stop_;
    std::vector<Def> renamed_;
    std::map<EndKey, std::vector<Tie>> lines_; // by a type in a line with that of a renamed one
    std::map<EndKey, Types> bases_;
    std::map<EndKey, Types> built_;
};

/// Those that the index has beside `family`, but for one that the editor shows no more or in a type
/// that has nothing to do with theirs by now.
void add_indexed(Service& service, const Symbol& symbol, const indexer::NameFamily& family,
                 const std::string& new_name, const std::stop_token& stop, const auto& around,
                 Ends& out) {
    if (!symbol.snap || symbol.row == kNoRow || family.nodes.empty()) {
        return;
    }
    const auto& snap = *symbol.snap;
    const auto defined = [&](Row row) {
        return indexer::DefinedIn{&snap.files()[snap.row_file(row)]->extracted->surface(),
                                  snap.row_def(row)};
    };
    for (const auto& each : indexer::taken_beside(snap, family.nodes, new_name)) {
        if (!each.one && std::ranges::none_of(family.nodes, [&](std::uint32_t node) {
                const auto one = defined(snap.graph().ref(node).row);
                const auto other = defined(each.row);
                return indexer::side_by_side(one, other) == indexer::SideBySide::perhaps &&
                       may_run_the_other(one, other);
            })) {
            continue; // both may stand side by side, or it is not told whether they do
        }
        Symbol other = symbol_for_row(service, symbol.folder, symbol.snap, each.row, true, stop);
        if (other.view && other.def == kNone) {
            continue;
        }
        Around* texts = each.where == indexer::TakenBeside::Where::there ? nullptr : around();
        if (texts == nullptr || !texts->apart(other)) {
            out.add(std::move(other));
        }
    }
}

} // namespace

void refuse_taken(Service& service, Places& places, const Renamed& what,
                  const std::string& new_name, const std::stop_token& stop) {
    const auto& renamed = what.symbols;
    if (renamed.empty()) {
        return;
    }
    const Symbol& first = renamed.front();
    const auto snap = first.snap     ? first.snap
                      : first.folder ? first.folder->snapshot(stop)
                                     : nullptr;
    const std::string language = first.row != kNoRow
                                     ? std::string(first.snap->symbols().language(first.row))
                                     : first.view->facts(stop).language;
    const auto documents =
        snap ? unsaved_documents(service, first.folder, *snap, language) : std::vector<Unsaved>{};
    std::optional<Around> read; // for the first that has the name: most often nothing has
    const auto around = [&]() -> Around* {
        if (!read && !documents.empty()) {
            read.emplace(service, places, snap, renamed, new_name, stop);
        }
        return read ? &*read : nullptr;
    };
    Ends found;
    add_indexed(service, first, what.family, new_name, stop, around, found);
    for (const Symbol& each : renamed) {
        add_typed(service, each, new_name, stop, found);
    }
    const auto look = [&](Symbol other) {
        if (around()->hides(other)) {
            found.add(std::move(other));
        }
    };
    for (const auto& document : documents) {
        if (document.view->language() == nullptr) {
            continue;
        }
        for (const auto def : document.view->declared(stop).called(new_name)) {
            look(asked_of(service, first.folder, snap, document, stop).symbol(def, true, new_name));
        }
    }
    if (!documents.empty()) { // else the index has said it
        for_same_name_rows(*snap, new_name, language, [&](Row row) {
            if (around()->may_hide(row)) {
                look(symbol_for_row(service, first.folder, snap, row, true, stop));
            }
            return true;
        });
    }
    // Of a module of Elixir its spellings have told it (rename_modules.hpp).
    const bool module = first.snap && first.row != kNoRow &&
                        indexer::elixir_module(first.snap->symbols(), first.row);
    std::set<std::string> lines;
    if (!module) {
        auto there = taken_at_sites(service, places, first, what.family, what.files, what.sites,
                                    documents, new_name, stop);
        lines = std::move(there.lines);
        for (Symbol& each : there.elsewhere) {
            found.add(std::move(each));
        }
    }
    for (const Symbol& each : found.take()) {
        if (const auto at = place(places, each, stop)) {
            lines.insert(line_in(at->text, at->name.begin));
        }
    }
    if (!lines.empty()) {
        refuse("rename of `" + first.name + "` refused: `" + new_name +
                   "` is something else there already (" + first_ten({lines.begin(), lines.end()}) +
                   "), and one of the two would hide the other, or be called in its place; nothing "
                   "was changed",
               "choose another name, or rename those first; or use the MCP rename tool, whose keep "
               "says that this is meant");
    }
}

} // namespace ulsp::lsp::detail
