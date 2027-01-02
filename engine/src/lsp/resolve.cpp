// Which definitions a name of a document means: a local of it, what the block around it declares,
// what the index proved of that very place, what its text says since, and last whatever is called
// so (navigation.hpp).
#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/parse/node_parts.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/reference_sites.hpp"
#include "lsp/asked.hpp"
#include "lsp/compared.hpp"
#include "lsp/included_files.hpp"
#include "lsp/other_names.hpp"
#include "lsp/patterns.hpp"
#include "lsp/unsaved.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::seen_at;
using analysis::graph::Provenance;

bool proven(const indexer::QueryEdge& edge) noexcept {
    return edge.candidates == 0 && !analysis::graph::is_candidate(edge.kind) &&
           edge.provenance == Provenance::resolved;
}

TSNode cursor_node(const analysis::parse::TreeHandle& tree, const Cursor& cursor) {
    return tree ? ts_node_named_descendant_for_byte_range(ts_tree_root_node(tree.get()),
                                                          cursor.begin, cursor.end)
                : TSNode{};
}

bool python_attribute_selector(TSNode name) {
    if (ts_node_is_null(name)) {
        return false;
    }
    const TSNode parent = ts_node_parent(name);
    return analysis::parse::type_of(parent) == "attribute" &&
           ts_node_eq(name, analysis::parse::field(parent, "attribute"));
}

/// True when definition `def`'s scope (its parent) contains `at` (a def index or kNone).
bool visible_from(const FileFacts& facts, std::uint32_t def, std::uint32_t at) {
    const std::uint32_t scope = facts.defs.parent[def];
    for (std::uint32_t e = at;; e = facts.defs.parent[e]) {
        if (e == scope) {
            return true;
        }
        if (e == kNone) {
            return scope == kNone;
        }
    }
}

/// The definition that a bare name means because the function around it, or a block in that,
/// declares it: before what an import of the file binds. kNone: none does, or two of one block.
std::uint32_t declared_around(const Asked& ask, const Cursor& cursor) {
    const FileFacts& facts = ask.facts;
    if (cursor.kind != Cursor::Kind::reference || facts.refs.receiver[cursor.index].length != 0 ||
        facts.refs.context[cursor.index] == analysis::extract::RefContext::import) {
        return kNone;
    }
    std::uint32_t nearest = kNone;
    std::uint32_t begin = 0;
    bool two = false;
    for (const auto d : ask.view->declared(ask.stop).called(cursor.name)) {
        const auto seen = analysis::extract::seen_within(facts, d);
        if (analysis::extract::is_member(facts, d) || seen.empty() || cursor.begin < seen.begin ||
            cursor.begin >= seen.end) {
            continue;
        }
        if (nearest == kNone || seen.begin >= begin) { // blocks stand in one another
            two = nearest != kNone && seen.begin == begin;
            nearest = d;
            begin = seen.begin;
        }
    }
    return two ? kNone : nearest;
}

} // namespace

/// The document as it was indexed.
static indexer::RecordPtr indexed_record(const Context& ctx) {
    if (!ctx.snap || !ctx.file || ctx.snap->files()[*ctx.file]->is_config()) {
        return nullptr;
    }
    return ctx.snap->files()[*ctx.file];
}

Asked::Asked(Service& backend, const ViewPtr& document, const std::stop_token& stopping)
    : Asked(backend, document, context_of(backend, *document, stopping), stopping) {}

Asked::Asked(Service& backend, ViewPtr document, Context context, std::stop_token stopping)
    : service(backend), view(std::move(document)), ctx(std::move(context)),
      stop(std::move(stopping)), facts(view->facts(stop)), record(indexed_record(ctx)),
      indexed(record != nullptr && record->content == view->content()) {}

Row Asked::row(std::uint32_t def) const {
    return ctx.snap && ctx.file ? indexed_row(*ctx.snap, *ctx.file, *view, def, stop) : kNoRow;
}

Symbol Asked::symbol(std::uint32_t def, bool certain, std::string name) const {
    const Row row = this->row(def);
    return {ctx.folder,     row == kNoRow ? nullptr : ctx.snap, row, view, def, certain,
            std::move(name)};
}

std::span<const indexer::QueryEdge> Asked::uses(std::uint32_t source, std::string_view name) {
    const auto [known, fresh] = uses_.try_emplace(source);
    if (fresh) {
        for (const indexer::QueryEdge& e : ctx.snap->graph().out(source)) {
            const auto row = ctx.snap->graph().ref(e.node).row;
            if (indexer::is_dependency(e.kind) && row != indexer::kNoIndex) {
                known->second[ctx.snap->symbols().name(row)].push_back(e);
            }
        }
    }
    const auto its = known->second.find(name);
    return its == known->second.end() ? std::span<const indexer::QueryEdge>{} : its->second;
}

indexer::FileRefs& Asked::read() {
    if (read_ == nullptr) {
        read_ = std::make_unique<indexer::FileRefs>(*ctx.snap);
    }
    return *read_;
}

const std::set<std::string, std::less<>>& Asked::included_anew() {
    if (included_) {
        return *included_;
    }
    included_.emplace();
    if (facts.language != "cpp" || record == nullptr || indexed) {
        return *included_;
    }
    const auto specs = [](const FileFacts& of) {
        std::set<std::string_view> out;
        for (const auto spec : of.imports.spec) {
            out.insert(of.str(spec));
        }
        return out;
    };
    const FileFacts& was = record->extracted->facts();
    if (std::ranges::includes(specs(was), specs(facts))) {
        return *included_;
    }
    IncludedFiles files(service, ctx.folder, ctx.snap, stop);
    *included_ = files.all(ctx.relative, facts);
    for (const auto& path : files.all(ctx.relative, was)) {
        included_->erase(path);
    }
    return *included_;
}

bool Asked::brings(const Symbol& symbol) {
    return symbol.row != kNoRow &&
           included_anew().contains(symbol.snap->symbols().path(symbol.row));
}

bool Asked::overloaded_anew(std::uint32_t ref) {
    const auto& refs = facts.refs;
    // A member is of its class, which no other header opens.
    const bool on_a_value = refs.receiver[ref].length != 0 && refs.receiver_is_path[ref] == 0;
    if (refs.context[ref] != analysis::extract::RefContext::call || on_a_value) {
        return false;
    }
    const auto& anew = included_anew();
    if (anew.empty()) {
        return false;
    }
    const auto [known, fresh] = overloaded_.try_emplace(facts.written(ref), false);
    if (!fresh) {
        return known->second;
    }
    bool& out = known->second;
    const auto& t = ctx.snap->symbols();
    for_same_name_rows(*ctx.snap, known->first, facts.language, [&](Row row) {
        out = t.kind[row] == analysis::graph::NodeKind::function && anew.contains(t.path(row));
        return !out;
    });
    for (const auto& document : unsaved_documents(service, ctx.folder, *ctx.snap, facts.language)) {
        if (!out && anew.contains(document.relative)) {
            const auto& kinds = document.view->facts(stop).defs.kind;
            out = std::ranges::any_of(document.view->declared(stop).called(known->first),
                                      [&](std::uint32_t def) {
                                          return kinds[def] == analysis::extract::DefKind::function;
                                      });
        }
    }
    return out;
}

Cursor Asked::cursor(std::uint32_t ref) const {
    const auto name = facts.written(ref);
    const auto at = identifier_in(view->text(), facts.refs.range[ref].bytes, name);
    return {Cursor::Kind::reference,  ref, std::string(name), at.begin, at.end,
            facts.refs.enclosing[ref]};
}

Cursor Asked::cursor(std::uint32_t ref, std::string name) const {
    Cursor out = cursor(ref);
    out.name = std::move(name);
    return out;
}

/// The parameter that keyword label `ref` of the document binds, as the index has it of the calls
/// that stood as the one around it does.
static std::optional<indexer::ParameterRef> bound_by(const Asked& ask, std::uint32_t ref) {
    const auto& snap = *ask.ctx.snap;
    if (!ask.ctx.file) {
        return std::nullopt; // the index has no call of it
    }
    const auto file = *ask.ctx.file;
    if (ask.indexed) {
        return indexer::keyword_parameter(snap, file, ref);
    }
    const auto call = *ask.facts.refs.keyword_owner(ref);
    if (ask.record == nullptr || call == kNone) {
        return std::nullopt;
    }
    const auto compared = ask.view->compared(ask.record, ask.stop);
    const auto* were = compared->as(call);
    if (were == nullptr) {
        return std::nullopt;
    }
    const FileFacts& indexed = ask.record->extracted->facts();
    const auto& refs = indexed.refs;
    std::optional<indexer::ParameterRef> out;
    for (std::size_t k = 0; k < refs.keyword_labels.size(); ++k) {
        const auto label = refs.keyword_labels[k];
        const auto its = refs.keyword_calls[k];
        if (its == kNone ||
            indexed.str(refs.name[label]) != ask.facts.str(ask.facts.refs.name[ref]) ||
            std::ranges::find(*were, refs.range[its].bytes.begin) == were->end()) {
            continue;
        }
        const auto one = indexer::keyword_parameter(snap, file, label);
        if (!one || (out && (out->file != one->file || out->parameter != one->parameter))) {
            return std::nullopt;
        }
        out = one;
    }
    return out;
}

std::vector<Symbol> resolve_past_locals(Asked& ask, const Cursor& cursor) {
    const FileFacts& facts = ask.facts;
    const Context& ctx = ask.ctx;
    std::vector<Symbol> out;
    if (cursor.kind == Cursor::Kind::reference && facts.refs.keyword_owner(cursor.index)) {
        if (ctx.snap && ctx.file) {
            if (const auto p = bound_by(ask, cursor.index)) {
                Symbol target{ctx.folder, ctx.snap, kNoRow, nullptr, kNone, true, cursor.name};
                target.requires_exact_text = true;
                target.param = target.param_indexed = p->parameter;
                target.param_file = p->file;
                target.view = open_view(ask.service, *ctx.folder, ctx.snap->files()[p->file]->path);
                if (target.view) {
                    target.param = live_param(*ctx.snap, *p, *target.view, ask.stop);
                }
                if (target.param != kNone) {
                    out.push_back(std::move(target));
                }
            }
        }
        return out;
    }
    // `till.level = 1` calls `level=`, where a class has one: an `attr_accessor :level` is `level`.
    if (cursor.kind == Cursor::Kind::reference && sets(facts, cursor.index) &&
        cursor.name == facts.written(cursor.index)) {
        auto setters = resolve_past_locals(ask, ask.cursor(cursor.index, cursor.name + "="));
        if (std::ranges::any_of(setters, std::logical_not{}, &Symbol::namesake)) {
            return setters;
        }
    }
    // What the file itself has of the name, where the place sees it.
    const auto declared_here = [&] {
        std::vector<Symbol> own;
        for (const auto d : ask.view->declared(ask.stop).called(cursor.name)) {
            if (visible_from(facts, d, cursor.enclosing) && seen_at(facts, d, cursor.begin)) {
                own.push_back(ask.symbol(d, true, cursor.name));
            }
        }
        return own;
    };
    if (ctx.snap && ctx.file && cursor.kind == Cursor::Kind::reference) {
        const indexer::IndexSnapshot& snap = *ctx.snap;
        std::uint32_t source = snap.file_node(*ctx.file);
        if (cursor.enclosing != kNone) {
            const Row row = ask.row(cursor.enclosing);
            source = row == kNoRow ? indexer::kNoIndex : snap.row_node(row);
        }
        if (source != indexer::kNoIndex) {
            const bool bare = ask.indexed && facts.refs.receiver[cursor.index].length == 0;
            std::set<Row> seen;
            for (const indexer::QueryEdge& e : ask.uses(source, cursor.name)) {
                const auto& target = snap.graph().ref(e.node);
                const Row row = target.row;
                const bool hidden = bare && target.file == *ctx.file &&
                                    !seen_at(facts, snap.row_def(row), cursor.begin);
                if (!hidden && seen.insert(row).second) {
                    out.push_back(symbol_for_row(ask.service, ctx.folder, ctx.snap, row, proven(e),
                                                 ask.stop));
                }
            }
            hold_to_text(ask, cursor, source, out);
            if (ask.overloaded_anew(cursor.index)) {
                for (Symbol& each : out) {
                    each.certain = false;
                }
                add_namesakes(ask, cursor, seen, out);
            }
            // The text leaves out all that the index has for it: what was `pick(at: 1)` is
            // `pick(to: 1)` by now. It is as new here as any other, and may be of its own type.
            if (!out.empty() && facts.refs.receiver[cursor.index].length == 0 &&
                ask.view->language()->rules().receivers.implicit_self &&
                std::ranges::all_of(out, [&](const Symbol& each) {
                    return each.namesake && !seen.contains(each.row);
                })) {
                auto own = declared_here();
                if (!own.empty()) {
                    hold_in_sight(ask, cursor, own);
                }
                if (std::ranges::count_if(own, &Symbol::certain) == 1) {
                    out = std::move(own);
                }
            }
        }
    }
    if (out.empty()) {
        const auto tree =
            facts.language == "python" ? ask.view->tree() : analysis::parse::TreeHandle{};
        if (python_attribute_selector(cursor_node(tree, cursor))) {
            hold_to_value(ask, cursor, out);
        } else {
            out = declared_here();
            hold_in_sight(ask, cursor, out);
        }
    }
    std::stable_sort(out.begin(), out.end(), [&](const Symbol& a, const Symbol& b) {
        return std::tuple(!a.certain, a.view != ask.view) <
               std::tuple(!b.certain, b.view != ask.view);
    });
    return out;
}

std::vector<Symbol> resolve(Asked& ask, const Cursor& cursor) {
    const ViewPtr& view = ask.view;
    const FileFacts& facts = ask.facts;
    const Context& ctx = ask.ctx;
    std::vector<Symbol> out;
    const auto* names = view->names(ask.stop);
    if (const auto* member = names == nullptr ? nullptr : names->member_at(cursor.begin)) {
        return entries(ask.service, view, *member, ask.stop);
    }
    const auto local = local_at(view, facts, cursor.begin, ask.stop);
    if (cursor.kind == Cursor::Kind::definition && !local) {
        out.push_back(ask.symbol(cursor.index, true, cursor.name));
        // `self.scheme = 1`, of the `scheme: str` of a base.
        const auto& own = out.back();
        if (const auto of_base =
                own.snap ? indexer::declared_above(*own.snap, own.snap->row_node(own.row))
                         : indexer::kNoIndex;
            of_base != indexer::kNoIndex) {
            out = {symbol_for_row(ask.service, ctx.folder, ctx.snap,
                                  ctx.snap->graph().ref(of_base).row, true, ask.stop)};
        }
        return out;
    }
    if (local && local->shared) {
        out.push_back(ask.symbol(local->def, true, cursor.name));
        out.back().local = local;
        return out;
    }
    if (local) {
        Symbol symbol{ctx.folder, nullptr, kNoRow, view, local->def, true, cursor.name};
        symbol.local = local;
        const auto& spans = facts.params.span;
        if (const auto p = std::ranges::find(spans, local->declaration()); p != spans.end()) {
            symbol.param = static_cast<std::uint32_t>(p - spans.begin());
            if (ask.record != nullptr) { // calls that name it (`f(x=1)`) are the index's
                symbol.param_indexed =
                    indexed_param(*ctx.snap, *ctx.file, *view, symbol.param, ask.stop);
            }
            if (symbol.param_indexed != kNone) {
                symbol.snap = ctx.snap;
                symbol.param_file = *ctx.file;
            }
        }
        out.push_back(std::move(symbol));
        return out;
    }
    if (const auto def = declared_around(ask, cursor); def != kNone) {
        out.push_back(ask.symbol(def, true, cursor.name));
        return out;
    }
    return resolve_imported(ask, cursor);
}

std::vector<Symbol> resolve(Service& service, const ViewPtr& view, const Cursor& cursor,
                            const std::stop_token& stop) {
    Asked ask(service, view, stop);
    return resolve(ask, cursor);
}

std::vector<Symbol> resolve_past_locals(Service& service, const ViewPtr& view, const Cursor& cursor,
                                        const std::stop_token& stop) {
    Asked ask(service, view, stop);
    return resolve_past_locals(ask, cursor);
}

} // namespace ulsp::lsp::detail
