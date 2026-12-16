#include "lsp/navigation.hpp"

#include "analysis/resolve/family.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/index/reference_sites.hpp"

#include <algorithm>
#include <set>
#include <string_view>
#include <tuple>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::Span;
using analysis::graph::Provenance;

bool word_byte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_' || c == '$' || u >= 0x80U;
}

bool contains(Span span, std::uint32_t offset) noexcept {
    return span.begin <= offset && offset <= span.end && !span.empty();
}

struct Identity {
    std::string_view qualified_name;
    analysis::extract::DefKind kind;
    std::uint32_t ordinal;

    friend bool operator==(const Identity&, const Identity&) = default;
};

Identity identity(const FileFacts& facts, std::uint32_t def) {
    return {facts.str(facts.defs.qualified_name[def]), facts.defs.kind[def],
            facts.defs.ordinal[def]};
}

const FileFacts* snapshot_facts(const indexer::IndexSnapshot& snap, std::uint32_t file) {
    const auto& record = snap.files()[file];
    return record->is_config() ? nullptr : &record->extracted->facts();
}

bool proven(const indexer::QueryEdge& edge) noexcept {
    return edge.candidates == 0 && !analysis::graph::is_candidate(edge.kind) &&
           edge.provenance == Provenance::resolved;
}

} // namespace

namespace {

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
    return !ts_node_is_null(parent) && std::string_view(ts_node_type(parent)) == "attribute" &&
           ts_node_eq(name, ts_node_child_by_field_name(parent, "attribute", 9));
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

bool lexical_use(const FileFacts& facts, const Cursor& cursor) {
    if (cursor.kind == Cursor::Kind::word) {
        return true;
    }
    const auto context = facts.refs.context[cursor.index];
    return context == analysis::extract::RefContext::read ||
           context == analysis::extract::RefContext::write ||
           context == analysis::extract::RefContext::call;
}

} // namespace

std::optional<Span> python_local_definition(const DocView& view, const FileFacts& facts,
                                            const Cursor& cursor, const std::stop_token& stop) {
    if (facts.language != "python" || cursor.kind == Cursor::Kind::definition ||
        !lexical_use(facts, cursor) ||
        (cursor.kind == Cursor::Kind::reference && facts.refs.keyword_owner(cursor.index))) {
        return {};
    }
    const auto tree = view.tree();
    const TSNode node = cursor_node(tree, cursor);
    if (ts_node_is_null(node) || std::string_view(ts_node_type(node)) != "identifier" ||
        python_attribute_selector(node)) {
        return {};
    }
    if (const auto* locals = view.locals(stop)) {
        // Defaults execute before the owning function or lambda binds its parameters.
        std::vector<TSNode> excluded_scopes;
        for (auto parent = ts_node_parent(node); !ts_node_is_null(parent);
             parent = ts_node_parent(parent)) {
            const std::string_view kind(ts_node_type(parent));
            if (kind == "default_parameter" || kind == "typed_default_parameter") {
                const auto value = ts_node_child_by_field_name(parent, "value", 5);
                if (!ts_node_is_null(value) && ts_node_start_byte(value) <= cursor.begin &&
                    cursor.end <= ts_node_end_byte(value)) {
                    excluded_scopes.push_back(ts_node_parent(ts_node_parent(parent)));
                }
            }
        }
        if (const auto site = locals->definition_site(node, view.text(), excluded_scopes);
            site && !site->file_scope) {
            // Imports already carry the resolved destination of their binding.
            if (std::ranges::none_of(facts.imports.range, [&](const auto& range) {
                    return contains(range.bytes, site->position);
                })) {
                return Span{site->position, site->position + cursor.end - cursor.begin};
            }
        }
    }
    return {};
}

Span identifier_in(std::string_view text, Span span, std::string_view name) {
    if (span.end > text.size() || span.begin > span.end || name.empty()) {
        return span;
    }
    const std::string_view inside = text.substr(span.begin, span.end - span.begin);
    const std::size_t at = inside.rfind(name);
    if (at == std::string_view::npos) {
        return span;
    }
    const auto begin = span.begin + static_cast<std::uint32_t>(at);
    return {begin, begin + static_cast<std::uint32_t>(name.size())};
}

std::uint32_t enclosing_def(const FileFacts& facts, std::uint32_t offset) noexcept {
    std::uint32_t innermost = kNone;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (contains(facts.defs.range[d].bytes, offset)) {
            innermost = d; // document order: the last container is the innermost
        }
    }
    return innermost;
}

std::optional<Cursor> cursor_at(const DocView& view, const FileFacts& facts, std::uint32_t offset) {
    Cursor cursor;
    cursor.enclosing = enclosing_def(facts, offset);
    std::uint32_t best = UINT32_MAX;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const Span name = facts.defs.name_range[d].bytes;
        if (contains(name, offset) && name.end - name.begin < best) {
            best = name.end - name.begin;
            cursor = {Cursor::Kind::definition,
                      d,
                      std::string(facts.str(facts.defs.name[d])),
                      name.begin,
                      name.end,
                      cursor.enclosing};
        }
    }
    if (cursor.kind == Cursor::Kind::definition) {
        return cursor;
    }
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const std::string_view name = facts.str(facts.refs.name[r]);
        const Span ident = identifier_in(view.text(), facts.refs.range[r].bytes, name);
        if (contains(ident, offset) && ident.end - ident.begin < best) {
            best = ident.end - ident.begin;
            cursor = {Cursor::Kind::reference, r, std::string(name), ident.begin, ident.end,
                      facts.refs.enclosing[r]};
        }
    }
    if (cursor.kind == Cursor::Kind::reference) {
        return cursor;
    }
    const std::string_view text = view.text();
    std::uint32_t begin = std::min<std::uint32_t>(offset, static_cast<std::uint32_t>(text.size()));
    std::uint32_t end = begin;
    while (begin > 0 && word_byte(text[begin - 1])) {
        --begin;
    }
    while (end < text.size() && word_byte(text[end])) {
        ++end;
    }
    if (begin == end || std::isdigit(static_cast<unsigned char>(text[begin])) != 0) {
        return std::nullopt;
    }
    cursor.kind = Cursor::Kind::word;
    cursor.name = std::string(text.substr(begin, end - begin));
    cursor.begin = begin;
    cursor.end = end;
    return cursor;
}

Context context_of(Service& service, const DocView& view, const std::stop_token& stop) {
    Context context;
    const std::optional<std::filesystem::path>& path = view.path();
    if (!path) {
        return context;
    }
    const auto hit = service.folders().locate(path.value());
    if (!hit) {
        return context;
    }
    context.folder = hit->folder;
    context.relative = hit->relative;
    context.snap = hit->folder->snapshot(stop);
    if (context.snap) {
        context.file = context.snap->file_index(context.relative);
    }
    return context;
}

ViewPtr open_view(Service& service, const Folder& folder, std::string_view relative) {
    return service.documents().find_path(folder.root / std::filesystem::path(relative));
}

std::uint32_t live_def(const indexer::IndexSnapshot& snap, Row row, const FileFacts& live) {
    const FileFacts* indexed = snapshot_facts(snap, snap.row_file(row));
    if (indexed == nullptr) {
        return kNone;
    }
    const Identity want = identity(*indexed, snap.row_def(row));
    for (std::uint32_t d = 0; d < live.defs.size(); ++d) {
        if (identity(live, d) == want) {
            return d;
        }
    }
    return kNone;
}

Row indexed_row(const indexer::IndexSnapshot& snap, std::uint32_t file, const FileFacts& live,
                std::uint32_t def) {
    const FileFacts* indexed = snapshot_facts(snap, file);
    if (indexed == nullptr) {
        return kNoRow;
    }
    const Identity want = identity(live, def);
    for (const Row row : snap.rows_of_file(file)) {
        if (identity(*indexed, snap.row_def(row)) == want) {
            return row;
        }
    }
    return kNoRow;
}

void for_same_name_rows(const indexer::IndexSnapshot& snap, std::string_view name,
                        std::string_view language, const std::function<bool(Row)>& visit) {
    const std::string_view want = analysis::resolve::family(language);
    for (const Row row : snap.exact(name)) {
        if (!snap.symbols().live(row) || snap.symbols().name(row) != name) {
            continue;
        }
        const auto& file = snap.files()[snap.row_file(row)];
        if (file->is_config() ||
            analysis::resolve::family(file->extracted->summary().language) != want ||
            (want != "markdown" &&
             snap.symbols().kind[row] == analysis::graph::NodeKind::doc_section)) {
            continue;
        }
        if (!visit(row)) {
            return;
        }
    }
}

Symbol symbol_for_row(Service& service, const FolderPtr& folder, const indexer::SnapshotPtr& snap,
                      Row row, bool certain, const std::stop_token& stop) {
    Symbol symbol{
        folder, snap, row, nullptr, kNone, certain, std::string(snap->symbols().name(row))};
    const std::string& path = snap->files()[snap->row_file(row)]->path;
    if (ViewPtr view = open_view(service, *folder, path); view && view->language() != nullptr) {
        symbol.def = live_def(*snap, row, view->facts(stop));
        symbol.view = std::move(view);
    }
    return symbol;
}

std::vector<Symbol> resolve(Service& service, const ViewPtr& view, const Cursor& cursor,
                            const std::stop_token& stop) {
    const FileFacts& facts = view->facts(stop);
    const Context ctx = context_of(service, *view, stop);
    std::vector<Symbol> out;
    const auto live = [&](std::uint32_t def, bool certain) {
        const Row row =
            ctx.snap && ctx.file ? indexed_row(*ctx.snap, *ctx.file, facts, def) : kNoRow;
        out.push_back(
            {ctx.folder, row == kNoRow ? nullptr : ctx.snap, row, view, def, certain, cursor.name});
    };
    if (cursor.kind == Cursor::Kind::definition) {
        live(cursor.index, true);
        return out;
    }
    const bool indexed_text = ctx.snap && ctx.file &&
                              core::hash128(view->text()) == ctx.snap->files()[*ctx.file]->content;
    if (cursor.kind == Cursor::Kind::reference && facts.refs.keyword_owner(cursor.index)) {
        if (indexed_text) {
            if (const auto p = indexer::keyword_parameter(*ctx.snap, *ctx.file, cursor.index)) {
                Symbol target{ctx.folder, ctx.snap, kNoRow, nullptr, kNone, true, cursor.name};
                target.requires_exact_text = true;
                target.param = p->parameter;
                target.param_file = p->file;
                const auto& indexed = ctx.snap->files()[p->file];
                target.view = open_view(service, *ctx.folder, indexed->path);
                if (!target.view || core::hash128(target.view->text()) == indexed->content) {
                    out.push_back(std::move(target));
                }
            }
        }
        return out;
    }
    const bool python = facts.language == "python";
    if (const auto local = python_local_definition(*view, facts, cursor, stop)) {
        const auto& spans = facts.params.span;
        if (const auto p = std::ranges::find(spans, *local); p != spans.end()) {
            Symbol param{ctx.folder, nullptr, kNoRow, view, kNone, true, cursor.name};
            param.param = static_cast<std::uint32_t>(p - spans.begin());
            if (indexed_text) {
                param.snap = ctx.snap;
                param.param_file = *ctx.file;
            }
            out.push_back(std::move(param));
            return out;
        }
        const auto def =
            std::ranges::find(facts.defs.name_range, *local, &analysis::extract::Range::bytes);
        if (def != facts.defs.name_range.end()) {
            live(static_cast<std::uint32_t>(def - facts.defs.name_range.begin()), true);
        }
        return out;
    }
    const auto tree = python ? view->tree() : analysis::parse::TreeHandle{};
    const bool selector = python_attribute_selector(cursor_node(tree, cursor));
    if (ctx.snap && ctx.file) {
        const indexer::IndexSnapshot& snap = *ctx.snap;
        std::uint32_t source = snap.file_node(*ctx.file);
        if (cursor.enclosing != kNone) {
            const Row row = indexed_row(snap, *ctx.file, facts, cursor.enclosing);
            source = row == kNoRow ? indexer::kNoIndex : snap.row_node(row);
        }
        std::set<Row> seen;
        if (source != indexer::kNoIndex && cursor.kind == Cursor::Kind::reference) {
            // Graph edges aggregate every occurrence in a definition. Python
            // parameter uses need the current label or lexical binding above.
            for (const indexer::QueryEdge& e : snap.graph().out(source)) {
                const indexer::NodeRef& target = snap.graph().ref(e.node);
                if (!indexer::is_dependency(e.kind) || target.row == indexer::kNoIndex ||
                    snap.symbols().name(target.row) != cursor.name ||
                    !seen.insert(target.row).second) {
                    continue;
                }
                out.push_back(
                    symbol_for_row(service, ctx.folder, ctx.snap, target.row, proven(e), stop));
            }
        }
    }
    if (out.empty() && !selector) {
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if (facts.str(facts.defs.name[d]) == cursor.name &&
                visible_from(facts, d, cursor.enclosing)) {
                live(d, true);
            }
        }
    }
    if (out.empty() && ctx.snap && !selector) {
        // A common name can have thousands of same-family rows: stop at the cap
        // instead of resolving every one of them.
        for_same_name_rows(*ctx.snap, cursor.name, facts.language, [&](Row row) {
            out.push_back(symbol_for_row(service, ctx.folder, ctx.snap, row, false, stop));
            return out.size() < kMaxGuesses;
        });
    }
    std::stable_sort(out.begin(), out.end(), [&](const Symbol& a, const Symbol& b) {
        return std::tuple(!a.certain, a.view != view) < std::tuple(!b.certain, b.view != view);
    });
    return out;
}

std::vector<Symbol> twins(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    std::vector<Symbol> out;
    if (!symbol.snap || symbol.row == kNoRow) {
        return out;
    }
    const auto& graph = symbol.snap->graph();
    const auto self = symbol.snap->row_node(symbol.row);
    for (const auto node : graph.entity(self)) {
        if (node != self) {
            out.push_back(symbol_for_row(service, symbol.folder, symbol.snap, graph.ref(node).row,
                                         symbol.certain, stop));
        }
    }
    return out;
}

Places::Text Places::doc(const ViewPtr& view) {
    views_.push_back(view);
    return {view->uri(), &view->locator()};
}

std::optional<Places::Text> Places::file(const Folder& folder, std::string_view relative) {
    if (ViewPtr open = open_view(service_, folder, relative)) {
        return doc(open);
    }
    const std::filesystem::path path = folder.root / std::filesystem::path(relative);
    const std::string key = path.generic_string();
    auto found = disk_.find(key);
    if (found == disk_.end()) {
        auto mapped = core::MappedFile::open(path);
        if (!mapped) {
            return std::nullopt; // deleted since it was indexed
        }
        found =
            disk_.emplace(key, std::make_unique<Owned>(std::string(mapped.value().view()))).first;
    }
    return Text{service_.uri_for(folder, relative), &found->second->locator};
}

std::optional<DefPlace> place(Places& places, const Symbol& symbol, const std::stop_token& stop) {
    DefPlace out;
    if (symbol.param != kNone) {
        // A parameter has no definition row: facts and def stay unset.
        const FileFacts* facts = nullptr;
        if (symbol.view) {
            facts = &symbol.view->facts(stop);
            out.text = places.doc(symbol.view);
        } else if (symbol.snap && symbol.param_file != kNone) {
            const auto& indexed = symbol.snap->files()[symbol.param_file];
            auto text = places.file(*symbol.folder, indexed->path);
            if (!text || (symbol.requires_exact_text &&
                          core::hash128(text->locator->text()) != indexed->content)) {
                return std::nullopt;
            }
            facts = snapshot_facts(*symbol.snap, symbol.param_file);
            out.text = *text;
        }
        if (facts == nullptr || symbol.param >= facts->params.size()) {
            return std::nullopt;
        }
        out.name = out.whole = facts->params.span[symbol.param];
        return out;
    }
    if (symbol.view) {
        if (symbol.syntax_span) {
            out.text = places.doc(symbol.view);
            out.name = out.whole = *symbol.syntax_span;
            return out;
        }
        if (symbol.def == kNone) {
            return std::nullopt; // indexed, but gone from the open buffer
        }
        out.facts = &symbol.view->facts(stop);
        out.def = symbol.def;
        out.text = places.doc(symbol.view);
    } else if (symbol.snap && symbol.row != kNoRow) {
        const std::uint32_t file = symbol.snap->row_file(symbol.row);
        const auto& indexed = symbol.snap->files()[file];
        auto text = places.file(*symbol.folder, indexed->path);
        if (!text || (symbol.requires_exact_text &&
                      core::hash128(text->locator->text()) != indexed->content)) {
            return std::nullopt;
        }
        out.facts = snapshot_facts(*symbol.snap, file);
        if (out.facts == nullptr) {
            return std::nullopt;
        }
        out.def = symbol.snap->row_def(symbol.row);
        out.text = *text;
    } else {
        return std::nullopt;
    }
    out.name = out.facts->defs.name_range[out.def].bytes;
    out.whole = out.facts->defs.range[out.def].bytes;
    return out;
}

rpc::MutVal location_of(rpc::MutDoc& out, const DefPlace& place, text::PositionEncoding encoding) {
    return location_json(out, place.text.uri, *place.text.locator, place.name.begin, place.name.end,
                         encoding);
}

} // namespace ulsp::lsp::detail
