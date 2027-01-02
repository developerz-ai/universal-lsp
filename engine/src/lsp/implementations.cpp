// What implements a type or a method: by the edges of the index, and while documents show what that
// has not, by what their text says of each type in the line.
#include "engine/core/error.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "lsp/alike_defs.hpp"
#include "lsp/ends.hpp"
#include "lsp/rust_traits.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

using analysis::graph::EdgeKind;

namespace {

/// Whether `type` was built on `base` when both were indexed, by however many steps.
bool was_built_on(const indexer::IndexSnapshot& snap, Row type, Row base) {
    std::vector<Row> open{type};
    std::set<Row> seen{type};
    while (!open.empty()) {
        const auto node = snap.row_node(open.back());
        open.pop_back();
        for (const indexer::QueryEdge& e : snap.graph().out(node)) {
            const Row row = snap.graph().ref(e.node).row;
            if (row == kNoRow || !type_edge(e.kind) || !seen.insert(row).second) {
                continue;
            }
            if (row == base) {
                return true;
            }
            open.push_back(row);
        }
    }
    return false;
}

/// Whether the index has read `method` as it is: what overrides what goes by its parameters, by how
/// it is declared, and in Rust by the trait of its `impl`.
bool as_indexed(const Symbol& method, const std::stop_token& stop) {
    if (method.row == kNoRow || !method.view || method.def == kNone) {
        return method.row != kNoRow;
    }
    const FileFacts& now = method.view->facts(stop);
    const auto& snap = *method.snap;
    const FileFacts& was = snap.files()[snap.row_file(method.row)]->extracted->facts();
    const auto def = snap.row_def(method.row);
    return now.called_with(method.def) == was.called_with(def) &&
           now.receiver_of(method.def) == was.receiver_of(def) &&
           now.defs.modifiers[method.def] == was.defs.modifiers[def];
}

/// Whether `own`, of a type that is built on the one with `base`, implements that: by what the two
/// take, and by what its language wants said for it. `through`: `base` overrides one itself.
Fit implements(const Def& base, const Def& own, bool through) {
    namespace modifier = analysis::extract::modifier;
    const auto says = [](const Def& of, analysis::extract::Modifiers any) {
        return (of.facts->defs.modifiers[of.def] & any) != 0;
    };
    if (says(base, modifier::final_)) {
        return Fit::another;
    }
    const auto language = own.language();
    const bool asked = base.owner_kind == analysis::extract::DefKind::interface;
    const bool called = // on a value of the type it is `own` that runs
        language == "cpp" ? through || says(base, modifier::virtual_ | modifier::override_) ||
                                says(own, modifier::override_)
        : language == "kotlin"                        ? says(own, modifier::override_)
        : language == "csharp" || language == "swift" ? asked || says(own, modifier::override_)
                                                      : true;
    return called ? overrides(base, own) : Fit::another;
}

/// What implements a method while documents show what the index has not: each type that is built on
/// the one that has it is asked for its own, whether a document or the index has that type.
class LiveOverrides {
public:
    LiveOverrides(Service& service, const Symbol& method, const std::stop_token& stop)
        : service_(service), method_(method), stop_(stop), places_(service),
          snap_(method.snap     ? method.snap
                : method.folder ? method.folder->snapshot(stop)
                                : nullptr),
          base_(def_of(service, places_, snap_, method, stop)),
          through_(
              method.row != kNoRow &&
              !indexer::overridden_by(*method.snap, method.snap->row_node(method.row)).empty()) {
        if (base_ && base_->language() == "rust") {
            add_impls(); // whose trait says it
        } else if (base_ && base_->owner && !base_->written_out && !constructs()) {
            walk(*base_->owner);
        }
    }

    /// Those that the text says are its, but for what the index has told of already.
    std::vector<Symbol> take() { return std::move(found_); }

    /// Whether the index calls `other` one, and that is of what is no more: it was read when one of
    /// the two was declared otherwise, or when the type around it was built on the one that has the
    /// method and nothing between them had one. Whether it is one yet take() says.
    bool left(const Symbol& other) const {
        if (!base_ || !told(other)) {
            return base_.has_value();
        }
        const Row type = other.snap->symbols().parent[other.row];
        return base_->language() != "rust" && in_line(type) &&
               !direct_.contains(
                   key_of(symbol_for_row(service_, other.folder, other.snap, type, true, stop_)));
    }

private:
    /// From `owner` down. Below a type that has the method that one is what the others implement.
    void walk(const Symbol& owner) {
        std::vector<std::pair<Symbol, bool>> open{{owner, false}};
        types_.emplace(key_of(owner), false);
        while (!open.empty()) {
            if (stop_.stop_requested()) {
                throw core::Cancelled("lsp implementation", "stopped while types were read",
                                      "none: the request was cancelled");
            }
            const auto [from, below] = std::move(open.back());
            open.pop_back();
            for (Symbol& type : built_on(service_, from, stop_)) {
                type.certain = type.certain && from.certain;
                if (!below) {
                    direct_.insert(key_of(type));
                }
                const bool hidden = add_methods(type, below) || below;
                const auto [known, fresh] = types_.try_emplace(key_of(type), hidden);
                if (fresh || (known->second && !hidden)) { // it is reached another way
                    known->second = hidden;
                    open.emplace_back(std::move(type), hidden);
                }
            }
        }
    }

    /// Adds the methods of `type` that are of the one asked about, but for one that is `below`
    /// another; whether there is any.
    bool add_methods(const Symbol& type, bool below) {
        bool any = false;
        for (Symbol& each : of_name(type)) {
            if (told(each) && in_line(type.row) && !freed(each)) {
                any = any || has_edge(each);
                continue;
            }
            const auto its = def_of(service_, places_, snap_, each, stop_);
            const auto fit = its && base_ ? implements(*base_, *its, through_) : Fit::another;
            if (fit != Fit::another) {
                any = true;
                each.certain = type.certain && fit == Fit::same;
                if (!below) {
                    found_.push_back(std::move(each));
                }
            }
        }
        return any;
    }

    /// Those of Rust: an `impl` says the trait, wherever it stands.
    void add_impls() {
        if (!snap_) {
            return;
        }
        RustTraits traits(service_, method_.folder, snap_, stop_);
        const auto documents = unsaved_documents(service_, method_.folder, *snap_, "rust");
        led_elsewhere_ = RustTraits::lead_elsewhere(documents, *snap_, stop_);
        for (const auto& document : documents) {
            const Asked ask = asked_of(service_, method_.folder, snap_, document, stop_);
            for (const auto d : document.view->declared(stop_).called(method_.name)) {
                Symbol each = ask.symbol(d, true, method_.name);
                const auto its =
                    told(each) ? std::nullopt : def_of(service_, places_, snap_, each, stop_);
                const auto fit = its && base_ ? traits.implements(*base_, *its) : Fit::another;
                if (fit != Fit::another) {
                    each.certain = fit == Fit::same;
                    found_.push_back(std::move(each));
                }
            }
        }
        if (led_elsewhere_) {
            add_impls_of_the_index(traits, documents);
        }
    }

    /// Those of files that nobody touched, whose path leads through a `use` that was. No text is
    /// read for them: the facts say all of it.
    void add_impls_of_the_index(RustTraits& traits, const std::vector<Unsaved>& documents) {
        for_same_name_rows(*snap_, method_.name, "rust", [&](Row row) {
            const auto file = snap_->row_file(row);
            const auto& record = *snap_->files()[file];
            if (shown_otherwise(documents, file) ||
                record.extracted->facts().receiver_of(snap_->row_def(row)).empty()) {
                return !stop_.stop_requested();
            }
            Symbol each = symbol_for_row(service_, method_.folder, snap_, row, true, stop_);
            Def its;
            its.symbol = each;
            its.facts = each.view ? &each.view->facts(stop_) : &record.extracted->facts();
            its.def = each.view ? each.def : snap_->row_def(row);
            its.path = record.path;
            const auto fit = base_ ? traits.implements(*base_, its) : Fit::another;
            if (fit != Fit::another) {
                each.certain = fit == Fit::same;
                found_.push_back(std::move(each));
            }
            return !stop_.stop_requested();
        });
    }

    /// Whether the method makes an object of its type: no other type has that one.
    bool constructs() const {
        if (!snap_ || !base_ || !base_->owner) {
            return false;
        }
        const auto* language = snap_->languages().find(base_->language());
        return language != nullptr && language->constructs(method_.name, base_->owner->name);
    }

    /// Whether the index has `type` built on the one with the method.
    bool in_line(Row type) const {
        return type != kNoRow && base_ && base_->owner && base_->owner->row != kNoRow &&
               was_built_on(*snap_, type, base_->owner->row);
    }

    /// Whether the index says that `other` overrides the method, or implements it.
    bool has_edge(const Symbol& other) const {
        const auto& graph = snap_->graph();
        const auto its = graph.canonical(snap_->row_node(method_.row));
        return std::ranges::any_of(
            graph.out(snap_->row_node(other.row)), [&](const indexer::QueryEdge& e) {
                return e.kind == EdgeKind::overrides && graph.canonical(e.node) == its;
            });
    }

    /// Whether the index has `other` for an override of one that is none by now, and that one, by
    /// however many such steps, for one of the method: the text says what it overrides then.
    bool freed(const Symbol& other) const {
        const auto& graph = snap_->graph();
        const auto its = graph.canonical(snap_->row_node(method_.row));
        std::vector<Row> open{other.row};
        std::set<Row> seen{other.row};
        while (!open.empty()) {
            const Row from = open.back();
            open.pop_back();
            for (const indexer::QueryEdge& e : graph.out(snap_->row_node(from))) {
                if (e.kind != EdgeKind::overrides) {
                    continue;
                }
                if (graph.canonical(e.node) == its) {
                    if (from != other.row) {
                        return true;
                    }
                    continue;
                }
                const Row row = graph.ref(e.node).row;
                if (row != kNoRow && seen.insert(row).second && !stands(row)) {
                    open.push_back(row);
                }
            }
        }
        return false;
    }

    /// Whether the method of an indexed row is there as it was, by its name too.
    bool stands(Row row) const {
        const Symbol its = symbol_for_row(service_, method_.folder, snap_, row, true, stop_);
        return !its.view ||
               (its.def != kNone && as_indexed(its, stop_) &&
                its.view->facts(stop_).str(its.view->facts(stop_).defs.name[its.def]) == its.name);
    }

    /// What `type` declares by the name of the method.
    std::vector<Symbol> of_name(const Symbol& type) const {
        std::vector<Symbol> out;
        if (type.view && type.def != kNone) {
            const Asked ask =
                type.row == kNoRow
                    ? Asked(service_, type.view, stop_)
                    : asked_of(service_, type, type.snap->row_file(type.row), type.view, stop_);
            for (const auto d : type.view->declared(stop_).called(method_.name)) {
                if (ask.facts.defs.parent[d] == type.def) {
                    out.push_back(ask.symbol(d, true, method_.name));
                }
            }
        } else if (type.row != kNoRow) {
            const auto& t = type.snap->symbols();
            for_same_name_rows(*type.snap, method_.name, t.language(type.row), [&](Row row) {
                if (t.parent[row] == type.row) {
                    out.push_back(
                        symbol_for_row(service_, type.folder, type.snap, row, true, stop_));
                }
                return true;
            });
        }
        return out;
    }

    /// Whether what the index says of the two is said of what they are now. Which trait the `Load`
    /// of an `impl Load for Store` is no method says: another line of the text does, a `use`, or
    /// one of another file that this leads through.
    bool told(const Symbol& other) const {
        const bool by_a_path = base_ && base_->language() == "rust" && other.row != kNoRow;
        const auto changed = [&] {
            return other.view != nullptr &&
                   other.view->content() !=
                       other.snap->files()[other.snap->row_file(other.row)]->content;
        };
        return as_indexed(method_, stop_) && as_indexed(other, stop_) &&
               !(by_a_path && (led_elsewhere_ || changed()));
    }

    Service& service_;
    const Symbol& method_;
    std::stop_token stop_;
    Places places_;
    indexer::SnapshotPtr snap_;
    std::optional<Def> base_;
    bool through_;                 // the method overrides one in turn
    bool led_elsewhere_ = false;   // RustTraits::lead_elsewhere()
    std::map<EndKey, bool> types_; // whether it has the method, or one between it and the owner
    std::set<EndKey> direct_;      // those that a way leads to on which none between has it
    std::vector<Symbol> found_;
};

/// Whether `symbol` is a function, by its document or by the index.
bool is_callable(const Symbol& symbol, const std::stop_token& stop) {
    if (symbol.row != kNoRow) {
        return analysis::graph::callable(symbol.snap->symbols().kind[symbol.row]);
    }
    return symbol.view && symbol.def != kNone &&
           analysis::extract::callable(symbol.view->facts(stop).defs.kind[symbol.def]);
}

/// Whether the index says all there is of `symbol`: no document that may have a part in it shows
/// another text than it has. To ask the texts is to look at each type there is below.
bool index_has_all(Service& service, const Symbol& symbol) {
    return symbol.row != kNoRow && unsaved_documents(service, symbol.folder, *symbol.snap,
                                                     symbol.snap->symbols().language(symbol.row))
                                       .empty();
}

} // namespace

std::vector<Symbol> implementations_of(Service& service, const Symbol& symbol,
                                       const std::stop_token& stop) {
    Ends out;
    for (Symbol& type : built_on(service, symbol, stop)) {
        out.add(std::move(type));
    }
    if (!is_callable(symbol, stop)) {
        return out.take();
    }
    std::optional<LiveOverrides> live;
    if (!index_has_all(service, symbol)) {
        live.emplace(service, symbol, stop);
    }
    if (symbol.row != kNoRow) {
        const auto& graph = symbol.snap->graph();
        for (const indexer::QueryEdge& e : graph.in(symbol.snap->row_node(symbol.row))) {
            const Row row = graph.ref(e.node).row;
            if (e.kind != EdgeKind::overrides || row == kNoRow) {
                continue;
            }
            Symbol method = symbol_for_row(service, symbol.folder, symbol.snap, row, true, stop);
            const bool gone = method.view && method.def == kNone;
            if (!gone && !(live && live->left(method))) {
                out.add(std::move(method));
            }
        }
    }
    for (Symbol& method : live ? live->take() : std::vector<Symbol>{}) {
        out.add(std::move(method));
    }
    return out.take();
}

} // namespace ulsp::lsp::detail
