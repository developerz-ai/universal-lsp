#include "lsp/typed_kin.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "lsp/alike_defs.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/owners.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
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
std::set<std::pair<std::string_view, std::string_view>> bases_in(const FileFacts& facts) {
    std::set<std::pair<std::string_view, std::string_view>> out;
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
          folder_(first.folder), snap_(std::move(snap)) {}

    TypedKin find(const std::vector<Symbol>& family) {
        for (const Symbol& each : family) {
            if (auto def = def_of(each)) {
                known_.insert(key_of(each));
                members_.push_back(std::move(*def));
            }
        }
        if (!members_.empty()) {
            read_documents(members_.front().language());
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

    std::optional<Def> def_of(const Symbol& symbol) {
        const auto at = place(places_, symbol, stop_);
        if (!at || at->facts == nullptr || at->def == kNone) {
            return std::nullopt;
        }
        Def out{symbol, at->facts, at->def, signature_of(*at), at->text.uri, std::nullopt, {}};
        out.owner = owner_of(out);
        const auto around = out.owner ? place(places_, *out.owner, stop_) : std::nullopt;
        if (around && around->facts != nullptr && around->def != kNone) {
            out.owner_signature = signature_of(*around);
        }
        return out;
    }

    /// The type around it, or the one that stands before its name: `void Till::run() {}`,
    /// `func (t *Till) Run() {}`.
    std::optional<Symbol> owner_of(const Def& of) {
        const Symbol& symbol = of.symbol;
        if (!symbol.view) {
            const Row row = snap_->symbols().parent[symbol.row];
            const auto kind = row == kNoRow ? std::nullopt
                                            : analysis::graph::def_kind(snap_->symbols().kind[row]);
            return kind && names_type(*kind)
                       ? std::optional(symbol_for_row(service_, folder_, snap_, row, true, stop_))
                       : std::nullopt;
        }
        const Asked ask = asked(symbol.view);
        const auto& defs = of.facts->defs;
        const auto parent = defs.parent[of.def];
        if (parent != kNone && names_type(defs.kind[parent])) {
            return ask.symbol(parent, true, std::string(of.facts->str(defs.name[parent])));
        }
        const auto own = of.facts->str(defs.name[of.def]);
        auto path = of.qualified();
        path.remove_suffix(path.ends_with(own) ? own.size() : path.size());
        while (!path.empty() && !analysis::extract::name_byte(path.back())) {
            path.remove_suffix(1);
        }
        if (path.empty()) {
            return std::nullopt;
        }
        Owners owners(service_, ask.view, ask.ctx, stop_);
        const auto type = owners.named(path, owners.here());
        return type && names_type(type->kind()) ? std::optional(owners.symbol(*type))
                                                : std::nullopt;
    }

    Asked asked(const ViewPtr& view) const {
        const auto& path = view->path();
        const auto hit = path ? service_.folders().locate(*path) : std::nullopt;
        const std::string relative = hit ? hit->relative : std::string();
        return {service_, view, Context{folder_, relative, snap_, snap_->file_index(relative)},
                stop_};
    }

    /// The definitions of the name in the documents that the index has not, but for what a function
    /// has for itself, and whether one of them says other bases of its types than were indexed.
    void read_documents(std::string_view language) {
        for (const auto& document : unsaved_documents(service_, folder_, *snap_, language)) {
            Asked ask = asked_of(service_, folder_, snap_, document, stop_);
            typed_bases_ = typed_bases_ || !ask.record ||
                           bases_in(ask.facts) != bases_in(ask.record->extracted->facts());
            for (const auto d : ask.view->declared(stop_).called(name_)) {
                const auto local =
                    local_at(ask.view, ask.facts, ask.facts.defs.name_range[d].bytes.begin, stop_);
                Symbol symbol = ask.symbol(d, true, name_);
                if ((local && !local->shared) || known_.contains(key_of(symbol))) {
                    continue;
                }
                if (auto def = def_of(symbol)) {
                    candidates_.push_back(std::move(*def));
                }
            }
        }
    }

    /// Takes what goes with `member` out of the candidates, and of the index what does so since a
    /// base was typed.
    void look_around(const Def& member) {
        Types types;
        if (member.owner && !names_type(member.kind())) {
            walk(*member.owner, bases_of, types);
            walk(*member.owner, built_on, types);
        }
        const auto indexed = indexed_line(member);
        std::vector<Def> left;
        for (Def& each : std::exchange(candidates_, {})) {
            const auto fit = fits(member, each, types, indexed);
            if (fit == Fit::another) {
                left.push_back(std::move(each));
            } else {
                take(std::move(each), fit);
            }
        }
        candidates_ = std::move(left);
        if (types.empty()) {
            return;
        }
        std::vector<Row> rows;
        for_same_name_rows(*snap_, name_, member.language(), [&](Row row) {
            const Row type = snap_->symbols().parent[row];
            if (type != kNoRow && !indexed.contains(type)) {
                rows.push_back(row);
            }
            return true;
        });
        for (const Row row : rows) {
            const Symbol symbol = symbol_for_row(service_, folder_, snap_, row, true, stop_);
            auto def = known_.contains(key_of(symbol)) ? std::nullopt : def_of(symbol);
            const auto fit = def ? fits(member, *def, types, indexed) : Fit::another;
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

    /// Adds the types that `next` leads to from `type`, and from there on, and how sure it is.
    void walk(const Symbol& type, const auto& next, Types& out) {
        std::vector<std::pair<Symbol, Fit>> open{{type, Fit::same}};
        std::set<EndKey> seen{key_of(type)};
        while (!open.empty()) {
            const auto [from, sure] = std::move(open.back());
            open.pop_back();
            for (Symbol& each : next(service_, from, stop_)) {
                const auto fit = weaker(sure, each.certain ? Fit::same : Fit::perhaps);
                if (seen.insert(key_of(each)).second) {
                    out.emplace(key_of(each), fit);
                    open.emplace_back(std::move(each), fit);
                }
            }
        }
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

    /// Whether `other` goes with `member`, which has `types` around it and `indexed` in the index.
    Fit fits(const Def& member, const Def& other, const Types& types,
             const std::set<Row>& indexed) {
        const auto language = other.language();
        const bool both_indexed = other.symbol.row != kNoRow && member.symbol.row != kNoRow;
        if (names_type(member.kind())) {
            return fits_type(member, other);
        }
        if (names_type(other.kind())) { // `interface Till` beside `function Till`
            return !both_indexed && same_scope(member, other) && indexer::one_meaning(language)
                       ? Fit::same
                       : Fit::another;
        }
        if (implements_trait(member, other)) {
            return both_indexed ? Fit::another : Fit::same;
        }
        if (!member.owner || !other.owner) {
            const bool may = !both_indexed && !member.owner && !other.owner;
            return !may                                   ? Fit::another
                   : same_scope(member, other)            ? in_one_type(member, other)
                   : language == "c" || language == "cpp" ? declared_twice(member, other)
                                                          : Fit::another;
        }
        if (language == "rust" || (both_indexed && indexed.contains(other.owner->row))) {
            return Fit::another; // its trait says it, or the index has
        }
        if (same_definition(*member.owner, *other.owner)) {
            return in_one_type(member, other);
        }
        const auto type = types.find(key_of(*other.owner));
        if (type != types.end()) {
            return weaker(type->second, overrides(member, other));
        }
        return both_indexed ? Fit::another : by_shape(*member.owner, *other.owner, language);
    }

    /// Go and TypeScript take what has all that an interface has for one, and nothing says so where
    /// it is declared.
    Fit by_shape(const Symbol& a, const Symbol& b, std::string_view language) {
        if (language != "go" && !script(language)) {
            return Fit::another;
        }
        const auto [one, its] = shape_of(a);
        const auto [other, others] = shape_of(b);
        const bool apart =
            (one == DefKind::interface) != (other == DefKind::interface); // and not two of them
        return apart && (one == DefKind::interface ? std::ranges::includes(others, its)
                                                   : std::ranges::includes(its, others))
                   ? Fit::perhaps
                   : Fit::another;
    }

    /// What `type` is, and the names that its file gives it, sorted.
    std::pair<DefKind, std::set<std::string>> shape_of(const Symbol& type) {
        std::pair<DefKind, std::set<std::string>> out{DefKind::type, {}};
        const auto at = place(places_, type, stop_);
        if (!at || at->facts == nullptr || at->def == kNone) {
            return out;
        }
        const auto& defs = at->facts->defs;
        out.first = defs.kind[at->def];
        const std::string prefix(at->facts->str(defs.qualified_name[at->def]));
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            const auto name = at->facts->str(defs.name[d]);
            if (at->facts->str(defs.qualified_name[d]) == prefix + "." + std::string(name)) {
                out.second.emplace(name);
            }
        }
        return out;
    }

    Service& service_;
    std::stop_token stop_;
    Places places_;
    std::string name_;
    FolderPtr folder_;
    indexer::SnapshotPtr snap_;
    std::vector<Def> members_;
    std::vector<Def> candidates_;
    bool typed_bases_ = false;
    std::set<EndKey> known_;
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
