#include "engine/index/queries.hpp"
#include "engine/index/symbol_parts.hpp"
#include "lsp/ends.hpp"
#include "lsp/owners.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {

using analysis::extract::RefContext;
using analysis::graph::EdgeKind;

namespace {

using analysis::graph::is_candidate;

bool type_edge(EdgeKind kind) noexcept {
    return kind == EdgeKind::extends || kind == EdgeKind::extends_candidate ||
           kind == EdgeKind::implements;
}

/// Each once.
class Ends {
public:
    void add(Symbol symbol) {
        if (known_.insert(key_of(symbol)).second) {
            all_.push_back(std::move(symbol));
        }
    }

    std::vector<Symbol> take() { return std::move(all_); }

private:
    std::vector<Symbol> all_;
    std::set<EndKey> known_;
};

/// What the indexed text of files says behind `extends`: there a buffer of the file is asked. An
/// `impl` that stands apart from its type, and what no word says, an edge alone knows.
class SaidBases {
public:
    explicit SaidBases(const indexer::IndexSnapshot& snap) : snap_(snap) {}

    /// Whether the definition of `row` said there that it is built on `base`.
    bool of(Row row, Row base) {
        const auto file = snap_.row_file(row);
        const auto [known, fresh] = files_.try_emplace(file);
        auto& its = known->second;
        const FileFacts& facts = snap_.files()[file]->extracted->facts();
        for (std::uint32_t r = 0; fresh && r < facts.refs.size(); ++r) {
            if (facts.refs.context[r] == RefContext::inherit) {
                its.emplace(facts.refs.enclosing[r], facts.written(r));
            }
        }
        return std::ranges::any_of(
            names_in(facts, snap_.symbols().name(base)),
            [&](std::string_view name) { return its.contains({snap_.row_def(row), name}); });
    }

private:
    const indexer::IndexSnapshot& snap_;
    std::map<std::uint32_t, std::set<std::pair<std::uint32_t, std::string_view>>> files_;
};

/// What reference `ref` of a buffer, behind `extends`, says that the type around it is built on.
std::vector<Symbol> base_at(Asked& ask, std::uint32_t ref) {
    auto out = meant(ask, ref);
    std::erase_if(out, [](const Symbol& s) { return s.row == kNoRow && s.def == kNone; });
    if (out.empty()) { // the only type of the name, where a file sees it without an import
        Owners owners(ask.service, ask.view, ask.ctx, ask.stop);
        if (const auto base = owners.base(owners.here(), ref)) {
            out.push_back(owners.symbol(*base));
        }
    }
    return out;
}

/// Who the types of a buffer are built on: by each of them, all that it names.
std::map<std::uint32_t, std::vector<Symbol>> bases_in(Asked& ask,
                                                      const std::set<std::string_view>& names) {
    std::map<std::uint32_t, std::vector<Symbol>> out;
    const FileFacts& facts = ask.facts;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.context[r] == RefContext::inherit && facts.refs.enclosing[r] != kNone &&
            names.contains(facts.written(r))) {
            std::ranges::move(base_at(ask, r), std::back_inserter(out[facts.refs.enclosing[r]]));
        }
    }
    return out;
}

/// The types of the document of `ask` that say they are built on `symbol`.
void add_live(Asked& ask, const Symbol& symbol, Ends& out) {
    for (const auto& [def, bases] : bases_in(ask, names_in(ask.facts, symbol.name))) {
        const auto its = std::ranges::find_if(
            bases, [&](const Symbol& base) { return same_definition(base, symbol); });
        if (its != bases.end()) {
            out.add(ask.symbol(def, its->certain,
                               std::string(ask.facts.str(ask.facts.defs.name[def]))));
        }
    }
}

/// The type that `symbol`, a method, is declared in.
std::optional<Symbol> owner_of(Service& service, const Symbol& symbol,
                               const std::stop_token& stop) {
    const Row parent = symbol.row == kNoRow ? kNoRow : symbol.snap->symbols().parent[symbol.row];
    return parent == kNoRow ? std::nullopt
                            : std::optional(symbol_for_row(service, symbol.folder, symbol.snap,
                                                           parent, true, stop));
}

} // namespace

std::vector<Symbol> bases_of(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    Ends out;
    bool changed = false; // since it was indexed
    if (symbol.view && symbol.def != kNone) {
        Asked ask =
            symbol.row == kNoRow
                ? Asked(service, symbol.view, stop)
                : asked_of(service, symbol, symbol.snap->row_file(symbol.row), symbol.view, stop);
        if (!ask.indexed) {
            for (std::uint32_t r = 0; r < ask.facts.refs.size(); ++r) {
                if (ask.facts.refs.context[r] == RefContext::inherit &&
                    ask.facts.refs.enclosing[r] == symbol.def) {
                    for (Symbol& base : base_at(ask, r)) {
                        out.add(std::move(base));
                    }
                }
            }
            changed = true;
        }
    }
    if (symbol.row == kNoRow) {
        return out.take();
    }
    const auto& graph = symbol.snap->graph();
    SaidBases said(*symbol.snap);
    for (const indexer::QueryEdge& e : graph.out(symbol.snap->row_node(symbol.row))) {
        const Row row = graph.ref(e.node).row;
        if (type_edge(e.kind) && row != kNoRow && !(changed && said.of(symbol.row, row))) {
            out.add(symbol_for_row(service, symbol.folder, symbol.snap, row, !is_candidate(e.kind),
                                   stop));
        }
    }
    return out.take();
}

std::vector<Symbol> built_on(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    Ends out;
    const auto in_document = [&](const indexer::SnapshotPtr& snap, const Unsaved& document) {
        if (document.view->text().find(symbol.name) != std::string::npos) {
            Asked ask = asked_of(service, symbol.folder, snap, document, stop);
            add_live(ask, symbol, out);
        }
    };
    if (symbol.row == kNoRow) { // no file that is saved has heard of it
        const auto snap = symbol.folder ? symbol.folder->snapshot(stop) : nullptr;
        if (snap && symbol.view) {
            for (const auto& document : unsaved_documents(service, symbol.folder, *snap,
                                                          symbol.view->facts(stop).language)) {
                in_document(snap, document);
            }
        } else if (symbol.view) {
            Asked ask(service, symbol.view, stop);
            add_live(ask, symbol, out);
        }
        return out.take();
    }
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const Buffers buffers = changed_buffers(service, symbol.folder, snap);
    SaidBases said(snap);
    for (const indexer::QueryEdge& e : snap.graph().in(snap.row_node(symbol.row))) {
        const indexer::NodeRef& ref = snap.graph().ref(e.node);
        if (!type_edge(e.kind) || ref.row == kNoRow) {
            continue;
        }
        const bool changed = buffers.contains(ref.file);
        if (changed && said.of(ref.row, symbol.row)) {
            continue; // the buffer says it, or no longer
        }
        Symbol type = symbol_for_row(service, symbol.folder, symbol.snap, ref.row,
                                     !is_candidate(e.kind), stop);
        if (!changed || type.def != kNone) {
            out.add(std::move(type));
        }
    }
    for (const auto& document :
         unsaved_documents(service, symbol.folder, snap, snap.symbols().language(symbol.row))) {
        in_document(symbol.snap, document);
    }
    return out.take();
}

std::vector<Symbol> implementations_of(Service& service, const Symbol& symbol,
                                       const std::stop_token& stop) {
    Ends out;
    for (Symbol& type : built_on(service, symbol, stop)) {
        out.add(std::move(type));
    }
    if (symbol.row == kNoRow ||
        !analysis::graph::callable(symbol.snap->symbols().kind[symbol.row])) {
        return out.take();
    }
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const auto& graph = snap.graph();
    const Buffers buffers = changed_buffers(service, symbol.folder, snap);
    const auto owner = owner_of(service, symbol, stop);
    const auto types =
        owner && !buffers.empty() ? built_on(service, *owner, stop) : std::vector<Symbol>{};
    // Of a buffer: whether the type around the method was built on the owner and is no longer.
    const auto left = [&](const Symbol& method) {
        const Row type = snap.symbols().parent[method.row];
        if (!owner || type == kNoRow ||
            std::ranges::any_of(types, [&](const Symbol& each) { return each.row == type; })) {
            return false;
        }
        return std::ranges::any_of(graph.out(snap.row_node(type)), [&](const auto& e) {
            return type_edge(e.kind) && graph.ref(e.node).row == owner->row;
        });
    };
    for (const indexer::QueryEdge& e : graph.in(snap.row_node(symbol.row))) {
        const Row row = graph.ref(e.node).row;
        if (e.kind != EdgeKind::overrides || row == kNoRow) {
            continue;
        }
        Symbol method = symbol_for_row(service, symbol.folder, symbol.snap, row, true, stop);
        if (!buffers.contains(snap.row_file(row)) || (method.def != kNone && !left(method))) {
            out.add(std::move(method));
        }
    }
    // The method of the name that a type of a buffer has which is built on the owner since.
    for (const Symbol& type : types) {
        const auto file = type.row == kNoRow ? kNone : snap.row_file(type.row);
        if (!type.view || type.def == kNone || (file != kNone && !buffers.contains(file))) {
            continue;
        }
        const FileFacts& facts = type.view->facts(stop);
        Asked ask = file == kNone ? Asked(service, type.view, stop)
                                  : asked_of(service, symbol, file, type.view, stop);
        for (const auto d : type.view->declared(stop).called(symbol.name)) {
            if (facts.defs.parent[d] == type.def) {
                out.add(ask.symbol(d, type.certain, symbol.name));
            }
        }
    }
    return out.take();
}

Buffers changed_buffers(Service& service, const FolderPtr& folder,
                        const indexer::IndexSnapshot& snap) {
    Buffers out;
    for (const ViewPtr& view : service.documents().all()) {
        const auto& path = view->path();
        const auto hit =
            path && view->language() != nullptr ? service.folders().locate(*path) : std::nullopt;
        const auto file =
            hit && hit->folder == folder ? snap.file_index(hit->relative) : std::nullopt;
        if (file && !snap.files()[*file]->is_config() &&
            view->content() != snap.files()[*file]->content) {
            out.emplace(*file, view);
        }
    }
    return out;
}

Asked asked_of(Service& service, const Symbol& symbol, std::uint32_t file, const ViewPtr& view,
               const std::stop_token& stop) {
    return {service, view,
            Context{symbol.folder, symbol.snap->files()[file]->path, symbol.snap, file}, stop};
}

std::set<std::string_view> names_in(const FileFacts& facts, std::string_view name) {
    std::set<std::string_view> out{name};
    const auto& imports = facts.imports;
    const auto count = std::min(imports.bound_names.size(), imports.exported_names.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (facts.str(imports.exported_names[i]) == name) {
            out.insert(facts.str(imports.bound_names[i]));
        }
    }
    return out;
}

std::vector<Symbol> meant(Asked& ask, std::uint32_t ref) {
    auto out = resolve(ask, ask.cursor(ref));
    const auto proven = std::ranges::find_if(out, &Symbol::certain);
    if (proven != out.end()) {
        return {std::move(*proven)};
    }
    std::erase_if(out, [](const Symbol& s) { return s.namesake; });
    return out;
}

Reaches reaches(Asked& ask, const Cursor& cursor, const Symbol& symbol) {
    auto proven = resolve(ask, cursor);
    std::erase_if(proven, [](const Symbol& each) { return !each.certain; });
    const auto its = std::ranges::count_if(
        proven, [&](const Symbol& each) { return same_definition(each, symbol); });
    if (its == 0) {
        return proven.empty() ? Reaches::nothing : Reaches::another;
    }
    // `function pick(a: string); function pick(a: any) {}`: one function.
    const Symbol& first = proven.front();
    const bool one = indexer::one_meaning(ask.facts.language) &&
                     std::ranges::all_of(proven, [&](const Symbol& each) {
                         const auto& parents = ask.facts.defs.parent;
                         return each.view == ask.view && first.view == ask.view &&
                                each.def != kNone && first.def != kNone &&
                                parents[each.def] == parents[first.def];
                     });
    return one || std::cmp_equal(its, proven.size()) ? Reaches::it : Reaches::among;
}

bool may_be_called(const Symbol& symbol) {
    const auto kind = symbol.view->facts({}).defs.kind[symbol.def];
    return analysis::extract::callable(kind) || analysis::extract::names_type(kind);
}

EndKey key_of(const Symbol& symbol) {
    if (symbol.module != kNone) {
        return {.in = identity(*symbol.snap), .module = symbol.module};
    }
    if (symbol.row != kNoRow) {
        const auto& snap = *symbol.snap;
        return {.in = identity(snap), .node = snap.graph().canonical(snap.row_node(symbol.row))};
    }
    return {.in = symbol.view.get(), .def = symbol.def};
}

} // namespace ulsp::lsp::detail
