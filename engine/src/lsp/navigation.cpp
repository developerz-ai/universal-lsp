#include "lsp/navigation.hpp"

#include "analysis/parse/node_parts.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/reference_sites.hpp"
#include "lsp/patterns.hpp"
#include "lsp/unsaved.hpp"

#include <algorithm>
#include <cctype>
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

} // namespace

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
    // `operator Row()`: its name has a type in it, in C# is one, and that is what is pointed at.
    const bool around_a_type =
        cursor.kind == Cursor::Kind::definition &&
        (facts.defs.modifiers[cursor.index] & analysis::extract::modifier::implicit) != 0;
    if (cursor.kind == Cursor::Kind::definition && !around_a_type) {
        return cursor;
    }
    best += around_a_type ? 1 : 0;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const std::string_view name = facts.written(r);
        const Span ident = identifier_in(view.text(), facts.refs.range[r].bytes, name);
        // `class Low(n: Int) : Box(n)`: the call stands at its `(`, and behind it is `n`.
        const bool touches = offset < ident.end ||
                             (ident.end > ident.begin && word_byte(view.text()[ident.end - 1]));
        if (touches && contains(ident, offset) && ident.end - ident.begin < best) {
            best = ident.end - ident.begin;
            cursor = {Cursor::Kind::reference, r, std::string(name), ident.begin, ident.end,
                      facts.refs.enclosing[r]};
        }
    }
    if (cursor.kind == Cursor::Kind::reference || around_a_type) {
        return cursor;
    }
    cursor.kind = Cursor::Kind::word;
    // Not a word by its spelling alone: the `second` of Kotlin's "$second", `<my-part>`.
    const auto* names = view.names({});
    if (const auto* member = names == nullptr ? nullptr : names->member_at(offset)) {
        cursor.name = std::string(member->name);
        cursor.begin = member->position;
        cursor.end = member->end();
        return cursor;
    }
    if (const auto* use = names == nullptr ? nullptr : names->at(offset)) {
        cursor.name = std::string(use->name);
        cursor.begin = use->position;
        cursor.end = use->end();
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
    return service.documents().find_path(folder.root / core::path_from_utf8(relative));
}

std::uint32_t def_like(const FileFacts& from, std::uint32_t def, const FileFacts& in) {
    const Identity want = identity(from, def);
    for (std::uint32_t d = 0; d < in.defs.size(); ++d) {
        if (identity(in, d) == want) {
            return d;
        }
    }
    return kNone;
}

std::uint32_t live_def(const indexer::IndexSnapshot& snap, Row row, const FileFacts& live) {
    const FileFacts* indexed = snapshot_facts(snap, snap.row_file(row));
    return indexed == nullptr ? kNone : def_like(*indexed, snap.row_def(row), live);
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
    const auto& languages = snap.languages();
    const std::string_view want = languages.family(language);
    for (const Row row : snap.exact(name)) {
        if (!snap.symbols().live(row) || snap.symbols().name(row) != name) {
            continue;
        }
        const auto& file = snap.files()[snap.row_file(row)];
        if (file->is_config() || languages.family(file->extracted->summary().language) != want ||
            (want != "markdown" &&
             snap.symbols().kind[row] == analysis::graph::NodeKind::section)) {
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

std::vector<Symbol> resolve_past_locals(Service& service, const ViewPtr& view, const Cursor& cursor,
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
    const auto tree = facts.language == "python" ? view->tree() : analysis::parse::TreeHandle{};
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
            if (!indexed_text) {
                hold_to_text(service, ctx, *view, cursor, stop, out);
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
    const auto* names = view->names(stop);
    if (const auto* member = names == nullptr ? nullptr : names->member_at(cursor.begin)) {
        return entries(service, view, *member, stop);
    }
    const auto local = local_at(view, facts, cursor.begin, stop);
    if (cursor.kind == Cursor::Kind::definition && !local) {
        live(cursor.index, true);
        // `self.scheme = 1`, of the `scheme: str` of a base.
        const auto& own = out.back();
        if (const auto of_base =
                own.snap ? indexer::declared_above(*own.snap, own.snap->row_node(own.row))
                         : indexer::kNoIndex;
            of_base != indexer::kNoIndex) {
            out = {symbol_for_row(service, ctx.folder, ctx.snap, ctx.snap->graph().ref(of_base).row,
                                  true, stop)};
        }
        return out;
    }
    const bool indexed_text = ctx.snap && ctx.file &&
                              core::hash128(view->text()) == ctx.snap->files()[*ctx.file]->content;
    if (local && local->shared) {
        live(local->def, true);
        out.back().local = local;
        return out;
    }
    if (local) {
        Symbol symbol{ctx.folder, nullptr, kNoRow, view, local->def, true, cursor.name};
        symbol.local = local;
        const auto& spans = facts.params.span;
        if (const auto p = std::ranges::find(spans, local->declaration()); p != spans.end()) {
            symbol.param = static_cast<std::uint32_t>(p - spans.begin());
            if (indexed_text) {
                symbol.snap = ctx.snap; // calls that name it (`f(x=1)`) are the index's
                symbol.param_file = *ctx.file;
            }
        }
        out.push_back(std::move(symbol));
        return out;
    }
    return resolve_imported(service, view, cursor, stop);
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
    return {view->uri(), &view->locator(), view->client_version()};
}

std::optional<Places::Text> Places::file(const Folder& folder, std::string_view relative) {
    if (ViewPtr open = open_view(service_, folder, relative)) {
        return doc(open);
    }
    const std::string key = core::path_to_utf8(folder.root / core::path_from_utf8(relative));
    auto found = disk_.find(key);
    if (found == disk_.end()) {
        auto mapped = core::MappedFile::open_beneath(folder.root, core::path_from_utf8(relative));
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
    if (symbol.local && symbol.def == kNone) {
        out.text = places.doc(symbol.view);
        out.name = out.whole = symbol.local->declaration();
        return out;
    }
    if (symbol.param != kNone && !symbol.local) {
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
    if (symbol.module != kNone) {
        auto text = places.file(*symbol.folder, symbol.snap->files()[symbol.module]->path);
        if (!text) {
            return std::nullopt;
        }
        out.text = *text;
        return out; // where it starts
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
