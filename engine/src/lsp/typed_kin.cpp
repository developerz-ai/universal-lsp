#include "lsp/typed_kin.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "lsp/alike_defs.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/included_files.hpp"
#include "lsp/led_files.hpp"
#include "lsp/owners.hpp"
#include "lsp/rust_traits.hpp"
#include "lsp/type_imports.hpp"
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

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::names_type;
using analysis::graph::EdgeKind;

/// Which type of a file says that it is built on what.
using Bases = std::set<std::pair<std::string_view, std::string_view>>;

Bases bases_in(const FileFacts& facts) {
    Bases out;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.context[r] == analysis::extract::RefContext::inherit) {
            const auto in = facts.refs.enclosing[r];
            out.emplace(in == kNone ? "" : facts.str(facts.defs.qualified_name[in]),
                        facts.written(r));
        }
    }
    return out;
}

class Kin {
public:
    Kin(Service& service, const Symbol& first, indexer::SnapshotPtr snap, std::stop_token stop)
        : service_(service), stop_(std::move(stop)), places_(service), name_(first.name),
          folder_(first.folder), snap_(std::move(snap)), included_(service, folder_, snap_, stop_),
          traits_(service, folder_, snap_, stop_) {}

    TypedKin find(const std::vector<Symbol>& family) {
        for (const Symbol& each : family) {
            if (auto def = def_of(service_, places_, snap_, each, stop_)) {
                known_.insert(key_of(each));
                members_.push_back(std::move(*def));
            }
        }
        if (!members_.empty()) {
            read_documents(members_.front().language());
            // What the index has of a type below may be built on another since.
            typed_bases_ = typed_bases_ || std::ranges::any_of(members_, [&](const Def& member) {
                               return !led_files(service_, member.symbol, snap_, stop_).empty();
                           });
        }
        if (!members_.empty() && members_.front().language() == "rust" &&
            RustTraits::lead_elsewhere(unsaved_documents(service_, folder_, *snap_, "rust"), *snap_,
                                       stop_)) {
            ask_paths();
        }
        const bool fresh = std::ranges::any_of(
            members_, [](const Def& member) { return member.symbol.row == kNoRow; });
        if (fresh || !candidates_.empty() || typed_bases_) {
            for (std::size_t i = 0; i < members_.size(); ++i) { // which grow
                look_around(Def(members_[i]));
            }
        }
        return std::move(out_);
    }

private:
    using Types = std::map<EndKey, Fit>;

    /// What the type of a member has around it.
    struct Line {
        Types types;               // what it is built on, and what is on it, and how sure that is
        std::vector<Symbol> below; // of those, what is built on it
        std::set<EndKey> beside;   // what else one of `below` is built on
        std::set<Row> indexed;     // indexed_line()
    };

    /// Rust: whose trait an `impl` is of says a path, which leads elsewhere since a `use` was typed
    /// in its file or in another. What it says of two that the index has is not what that has said:
    /// a rename by either would leave one behind, or take one along that is another trait's.
    void ask_paths() {
        const std::vector<Def> family = members_;
        const auto goes_along = [&](const Def& other, Fit least) {
            return std::ranges::any_of(family, [&](const Def& each) {
                return each.symbol.row != kNoRow && traits_.implements(each, other) <= least;
            });
        };
        for (const Def& each : family) {
            if (family.size() > 1 && each.symbol.row != kNoRow && RustTraits::in_an_impl(each) &&
                !goes_along(each, Fit::same)) {
                out_.perhaps.push_back(each.symbol);
            }
        }
        std::vector<Row> rows;
        for_same_name_rows(*snap_, name_, "rust", [&](Row row) {
            rows.push_back(row);
            return true;
        });
        for (const Row row : rows) {
            const Symbol symbol = symbol_for_row(service_, folder_, snap_, row, true, stop_);
            auto def = known_.contains(key_of(symbol))
                           ? std::nullopt
                           : def_of(service_, places_, snap_, symbol, stop_);
            if (def && goes_along(*def, Fit::perhaps)) {
                take(std::move(*def), Fit::perhaps);
            }
        }
    }

    /// The definitions of the name in the documents that the index has not, but for what a function
    /// has for itself, and whether one of them says other bases of its types than were indexed: one
    /// that the index has no file of says so with any.
    void read_documents(std::string_view language) {
        for (const auto& document : unsaved_documents(service_, folder_, *snap_, language)) {
            Asked ask = asked_of(service_, folder_, snap_, document, stop_);
            typed_bases_ = typed_bases_ ||
                           bases_in(ask.facts) !=
                               (ask.record ? bases_in(ask.record->extracted->facts()) : Bases{});
            for (const auto d : ask.view->declared(stop_).called(name_)) {
                const auto local =
                    local_at(ask.view, ask.facts, ask.facts.defs.name_range[d].bytes.begin, stop_);
                Symbol symbol = ask.symbol(d, true, name_);
                // `$area` of PHP's `__construct(private $area)` is a parameter and a member.
                const bool own =
                    local && !local->shared && !analysis::extract::is_member(ask.facts, d);
                if (own || known_.contains(key_of(symbol))) {
                    continue;
                }
                if (auto def = def_of(service_, places_, snap_, symbol, stop_)) {
                    candidates_.push_back(std::move(*def));
                }
            }
        }
    }

    /// Takes what goes with `member` out of the candidates, and of the index what does so since a
    /// base was typed.
    void look_around(const Def& member) {
        const auto line = line_of(member);
        std::vector<Def> left;
        for (Def& each : std::exchange(candidates_, {})) {
            const auto fit = fits(member, each, line);
            if (fit == Fit::another) {
                left.push_back(std::move(each));
            } else {
                take(std::move(each), fit);
            }
        }
        candidates_ = std::move(left);
        // Of one that the index has, that says what it is another part of. Of one that was typed
        // nothing does: a header may declare it, or the type it is a member of have it already.
        const bool typed = member.symbol.row == kNoRow;
        if (line.types.empty() && !typed) {
            return;
        }
        const Row own = typed && member.owner ? member.owner->row : kNoRow;
        const bool of_any = typed && of_unnamed_object(member);
        std::vector<Row> rows;
        for_same_name_rows(*snap_, name_, member.language(), [&](Row row) {
            const auto& t = snap_->symbols();
            const Row type = t.parent[row];
            if ((typed && t.qualified_name(row) == member.qualified()) ||
                (type != kNoRow && !line.indexed.contains(type) &&
                 (of_any || type == own || !line.types.empty() ||
                  (t.kind[type] == analysis::graph::NodeKind::interface &&
                   RustTraits::in_an_impl(member))))) {
                rows.push_back(row);
            }
            return true;
        });
        for (const Row row : rows) {
            const Symbol symbol = symbol_for_row(service_, folder_, snap_, row, true, stop_);
            auto def = known_.contains(key_of(symbol))
                           ? std::nullopt
                           : def_of(service_, places_, snap_, symbol, stop_);
            const auto fit = def ? fits(member, *def, line) : Fit::another;
            if (fit != Fit::another) {
                take(std::move(*def), fit);
            }
        }
    }

    void take(Def def, Fit fit) {
        known_.insert(key_of(def.symbol));
        (fit == Fit::same ? out_.its : out_.perhaps).push_back(def.symbol);
        if (fit == Fit::same) {
            members_.push_back(std::move(def));
        }
    }

    Line line_of(const Def& member) {
        Line out;
        out.indexed = indexed_line(member);
        if (!member.owner || names_type(member.kind())) {
            return out;
        }
        walk(*member.owner, bases_of, out.types);
        out.below = walk(*member.owner, built_on, out.types);
        // `class S < Shape; prepend M; end` ties what M has to what Shape has. The index knows it
        // of what it has: this is for a text that says so, or that has one of the two.
        for (const Symbol& type : out.below) {
            if (typed(type) || typed(member.symbol)) {
                Types bases;
                walk(type, bases_of, bases);
                std::ranges::copy(bases | std::views::keys,
                                  std::inserter(out.beside, out.beside.end()));
            }
        }
        return out;
    }

    /// Whether the index has not got `symbol`, or not as its document shows it.
    bool typed(const Symbol& symbol) const {
        return symbol.row == kNoRow ||
               (symbol.view &&
                symbol.view->content() != snap_->files()[snap_->row_file(symbol.row)]->content);
    }

    /// Whether a type that is built on the one of `member` is built on `owner` too, which has
    /// `other`.
    bool tied(const Line& member, const Symbol& other, const Symbol& owner) {
        if (member.beside.contains(key_of(owner))) {
            return true;
        }
        if (member.below.empty() || !typed(other)) {
            return false;
        }
        Types below;
        walk(owner, built_on, below);
        return std::ranges::any_of(
            member.below, [&](const Symbol& type) { return below.contains(key_of(type)); });
    }

    /// Adds the types that `next` leads to from `type`, and from there on, and how sure it is.
    /// Those types.
    std::vector<Symbol> walk(const Symbol& type, const auto& next, Types& out) {
        std::vector<Symbol> all;
        std::vector<std::pair<Symbol, Fit>> open{{type, Fit::same}};
        Types seen{{key_of(type), Fit::same}}; // by the surest of the ways that lead there
        while (!open.empty()) {
            const auto [from, sure] = std::move(open.back());
            open.pop_back();
            for (Symbol& each : next(service_, from, stop_)) {
                const auto fit = weaker(sure, each.certain ? Fit::same : Fit::perhaps);
                const auto [known, fresh] = seen.try_emplace(key_of(each), fit);
                if (!fresh && known->second <= fit) {
                    continue;
                }
                known->second = fit;
                if (fresh) {
                    all.push_back(each);
                }
                open.emplace_back(std::move(each), fit);
            }
        }
        seen.erase(key_of(type));
        out.merge(seen);
        return all;
    }

    /// The types that the index has in a line with the one of `member`, and that one: of what they
    /// have it has said what goes together. None for a member that it has not.
    std::set<Row> indexed_line(const Def& member) const {
        std::set<Row> out;
        if (member.symbol.row == kNoRow || !member.owner || member.owner->row == kNoRow) {
            return out;
        }
        for (const bool up : {true, false}) {
            std::vector<Row> open{member.owner->row};
            std::set<Row> seen{member.owner->row};
            while (!open.empty()) {
                const auto node = snap_->row_node(open.back());
                open.pop_back();
                for (const auto& e : up ? snap_->graph().out(node) : snap_->graph().in(node)) {
                    const Row row = snap_->graph().ref(e.node).row;
                    const bool line = e.kind == EdgeKind::extends ||
                                      e.kind == EdgeKind::extends_candidate ||
                                      e.kind == EdgeKind::implements;
                    if (line && row != kNoRow && seen.insert(row).second) {
                        open.push_back(row);
                    }
                }
            }
            out.merge(seen);
        }
        return out;
    }

    /// Whether `other` goes with `member`, which has `line` around it.
    Fit fits(const Def& member, const Def& other, const Line& line) {
        const auto language = other.language();
        const bool both_indexed = other.symbol.row != kNoRow && member.symbol.row != kNoRow;
        if (names_type(member.kind())) {
            return other.symbol.row == kNoRow ? fits_type(member, other)
                   : names_type(other.kind()) ? fits_type(other, member)
                                              : Fit::another; // C's `stat()` beside its `struct`
        }
        if (names_type(other.kind())) { // `interface Till` beside `function Till`
            return !both_indexed && same_scope(member, other) && indexer::one_meaning(language)
                       ? Fit::same
                       : Fit::another;
        }
        if (const auto fit = both_indexed ? Fit::another : traits_.implements(member, other);
            fit != Fit::another) {
            return fit;
        }
        // `class Till` again, in a file of its own: a part of the one type, or another one.
        const auto as_part = [&] {
            const bool may =
                !both_indexed && opened(language) && member.qualified() == other.qualified();
            return may ? weaker(Fit::perhaps, in_one_type(member, other)) : Fit::another;
        };
        if (!member.owner && !other.owner) {
            return both_indexed                           ? Fit::another
                   : same_scope(member, other)            ? in_one_type(member, other)
                   : language == "c" || language == "cpp" ? declared_twice(member, other, included_)
                                                          : Fit::another;
        }
        if (!member.owner || !other.owner) { // whose type is not told
            const bool given = !both_indexed && (member.owner || other.owner) &&
                               of_unnamed_object(member.owner ? other : member);
            return given ? weaker(Fit::perhaps, overrides(member, other)) : as_part();
        }
        if (language == "rust" || (both_indexed && line.indexed.contains(other.owner->row))) {
            return Fit::another; // its trait says it, or the index has
        }
        if (same_definition(*member.owner, *other.owner)) {
            const auto one = constant_around(member);
            const auto its = constant_around(other);
            const bool apart = one != kNone && its != kNone && one != its;
            return apart ? Fit::another : in_one_type(member, other);
        }
        if (const auto fit = as_part(); fit != Fit::another) {
            return fit;
        }
        const auto type = line.types.find(key_of(*other.owner));
        if (type != line.types.end()) {
            return weaker(type->second, overrides(member, other));
        }
        if (tied(line, other.symbol, *other.owner)) {
            return weaker(Fit::perhaps, overrides(member, other));
        }
        return both_indexed ? Fit::another : by_shape(*member.owner, *other.owner, language);
    }

    /// Go and TypeScript take what has all that an interface has for one, and nothing says so where
    /// it is declared.
    Fit by_shape(const Symbol& a, const Symbol& b, std::string_view language) {
        if (language != "go" && !script(language)) {
            return Fit::another;
        }
        const auto& [one, its] = shape_of(a);
        const auto& [other, others] = shape_of(b);
        const bool apart =
            (one == DefKind::interface) != (other == DefKind::interface); // and not two of them
        return apart && (one == DefKind::interface ? std::ranges::includes(others, its)
                                                   : std::ranges::includes(its, others))
                   ? Fit::perhaps
                   : Fit::another;
    }

    /// What `type` is, and the names of its members, sorted: in Go any file of its package may have
    /// some of them.
    using Shape = std::pair<DefKind, std::set<std::string>>;

    const Shape& shape_of(const Symbol& type) {
        const auto [known, unread] =
            shapes_.try_emplace(key_of(type), DefKind::type, std::set<std::string>{});
        Shape& out = known->second;
        const auto at = unread ? place(places_, type, stop_) : std::nullopt;
        if (!at || at->facts == nullptr || at->def == kNone) {
            return out;
        }
        out.first = at->facts->defs.kind[at->def];
        const auto view = type.view ? type.view
                                    : source_view(service_, {folder_, {}, snap_, {}},
                                                  snap_->files()[snap_->row_file(type.row)]->path);
        if (!view) {
            return out; // it was deleted since
        }
        const Context ctx = context_of(service_, *view, stop_);
        Owners owners(service_, view, ctx, stop_);
        for (const Declared& each : owners.members({{at->facts, ctx.file, type.view}, at->def})) {
            out.second.emplace(each.name());
        }
        return out;
    }

    Service& service_;
    std::stop_token stop_;
    Places places_;
    std::string name_;
    FolderPtr folder_;
    indexer::SnapshotPtr snap_;
    IncludedFiles included_;
    RustTraits traits_;
    std::vector<Def> members_;
    std::vector<Def> candidates_;
    bool typed_bases_ = false;
    std::set<EndKey> known_;
    std::map<EndKey, Shape> shapes_; // none ever goes
    TypedKin out_;
};

} // namespace

TypedKin typed_kin(Service& service, const indexer::SnapshotPtr& snap,
                   const std::vector<Symbol>& family, const std::stop_token& stop) {
    const Symbol& first = family.front();
    const std::string language = first.row != kNoRow
                                     ? std::string(snap->symbols().language(first.row))
                                     : std::string(first.view->facts(stop).language);
    return unsaved_documents(service, first.folder, *snap, language).empty()
               ? TypedKin{}
               : Kin(service, first, snap, stop).find(family);
}

} // namespace ulsp::lsp::detail
