// L3 over the relationship graph: workspace/symbol (the index's ranked
// search), callHierarchy/* and typeHierarchy/*. A hierarchy item carries
// `data` naming its folder, its file and what tells it from the others in
// that, so the follow-up request finds it again in whatever text and
// snapshot are current by then.
#include "analysis/index/beside_code.hpp"
#include "engine/index/queries.hpp"
#include "lsp/asked.hpp"
#include "lsp/ends.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>

namespace ulsp::lsp::detail {
namespace {

/// What tells a definition from the others of its file, also in another text of it.
struct Identity {
    std::string_view qualified_name;
    std::int64_t kind = 0;
    std::uint32_t ordinal = 0;
};

Identity identity(const FileFacts& facts, std::uint32_t def) {
    return {facts.str(facts.defs.qualified_name[def]), symbol_kind(facts.defs.kind[def]),
            facts.defs.ordinal[def]};
}

/// How many definitions of `facts` have the full name and the kind of `its`.
std::uint32_t alike(const FileFacts& facts, const Identity& its) {
    std::uint32_t out = 0;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        out += facts.str(facts.defs.qualified_name[d]) == its.qualified_name &&
                       symbol_kind(facts.defs.kind[d]) == its.kind
                   ? 1U
                   : 0U;
    }
    return out;
}

/// How many definitions before `def` have its full name, its kind and what it takes, `takes`: C++
/// declares a function and has its body further down.
std::uint32_t turn_of(const FileFacts& facts, std::uint32_t def, std::string_view takes) {
    const Identity its = identity(facts, def);
    std::uint32_t out = 0;
    for (std::uint32_t d = 0; d < def; ++d) {
        const Identity each = identity(facts, d);
        out += each.qualified_name == its.qualified_name && each.kind == its.kind &&
                       what_it_takes(facts, d) == takes
                   ? 1U
                   : 0U;
    }
    return out;
}

/// The definition of `facts` that `data` of an item names, or kNone. Of overloads its parameters
/// say which: one that was typed above it has its ordinal by now. Where none has those, they were
/// changed, and its ordinal says it; but where there are more of the name than there were, or less,
/// nobody tells whether it is the one that is gone.
std::uint32_t named_by(const rpc::JsonValue& data, const FileFacts& facts) {
    const std::string_view name = data.require("qualifiedName").as_string();
    const rpc::JsonValue kind = data.field("kind");
    const rpc::JsonValue ordinal = data.field("ordinal");
    const rpc::JsonValue parameters = data.field("parameters");
    const rpc::JsonValue overloads = data.field("overloads");
    const rpc::JsonValue turn = data.field("turn");
    std::uint32_t before = turn.present() ? turn.as_uint32() : 0;
    std::uint32_t placed = kNone;
    std::uint32_t taking = kNone; // the same parameters
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const Identity its = identity(facts, d);
        if (its.qualified_name != name || (kind.present() && its.kind != kind.as_int())) {
            continue;
        }
        const bool same = parameters.present() && what_it_takes(facts, d) == parameters.as_string();
        const bool there = !ordinal.present() || its.ordinal == ordinal.as_uint32();
        if ((same && before == 0) || (there && !parameters.present())) {
            return d;
        }
        before -= same ? 1U : 0U;
        taking = same && taking == kNone ? d : taking;
        placed = there && placed == kNone ? d : placed;
    }
    if (taking != kNone || placed == kNone) {
        return taking;
    }
    const bool as_many =
        !overloads.present() || alike(facts, identity(facts, placed)) == overloads.as_uint32();
    return as_many ? placed : kNone;
}

/// The path of the file that `symbol` is in, in its folder.
std::string path_of(Service& service, const Symbol& symbol) {
    if (symbol.module != kNone) {
        return symbol.snap->files()[symbol.module]->path;
    }
    if (symbol.row != kNoRow) {
        return symbol.snap->files()[symbol.snap->row_file(symbol.row)]->path;
    }
    const auto& path = symbol.view->path();
    const auto hit = path ? service.folders().locate(*path) : std::nullopt;
    return hit ? hit->relative : std::string{};
}

/// A hierarchy item for a definition, or for what a file runs outside of any. Null: it is gone.
rpc::MutVal item(Service& service, rpc::MutDoc& out, Places& places, const Symbol& symbol,
                 const std::stop_token& stop) {
    const std::string path = path_of(service, symbol);
    if (!symbol.folder || path.empty()) {
        return nullptr; // a document of no workspace: nobody finds it again
    }
    rpc::MutVal data = out.object();
    out.set(data, "folder", out.string(symbol.folder->uri));
    out.set(data, "path", out.string(path));
    rpc::MutVal result = out.object();
    if (symbol.row == kNoRow && symbol.def == kNone) {
        const auto text = symbol.module == kNone ? std::optional(places.doc(symbol.view))
                                                 : places.file(*symbol.folder, path);
        if (!text) {
            return nullptr;
        }
        out.set(result, "name", out.string(path.substr(path.find_last_of('/') + 1)));
        out.set(result, "kind", out.integer(1));
        out.set(result, "detail", out.string(path));
        out.set(result, "uri", out.string(text->uri));
        out.set(result, "range", range_json(out, *text->locator, 0, 0, service.encoding()));
        out.set(result, "selectionRange",
                range_json(out, *text->locator, 0, 0, service.encoding()));
        out.set(result, "data", data);
        return result;
    }
    const auto at = place(places, symbol, stop);
    if (!at || at->facts == nullptr) {
        return nullptr;
    }
    const Identity its = identity(*at->facts, at->def);
    out.set(data, "qualifiedName", out.string(its.qualified_name));
    out.set(data, "kind", out.integer(its.kind));
    out.set(data, "ordinal", out.integer(its.ordinal));
    if (const auto takes = what_it_takes(*at->facts, at->def); !takes.empty()) {
        out.set(data, "parameters", out.string(takes));
        out.set(data, "turn", out.integer(turn_of(*at->facts, at->def, takes)));
        out.set(data, "overloads", out.integer(alike(*at->facts, its)));
    }
    out.set(result, "name", out.string(at->facts->str(at->facts->defs.name[at->def])));
    out.set(result, "kind", out.integer(its.kind));
    out.set(result, "detail", out.string(its.qualified_name));
    out.set(result, "uri", out.string(at->text.uri));
    out.set(result, "range",
            range_json(out, *at->text.locator, std::min(at->whole.begin, at->name.begin),
                       std::max(at->whole.end, at->name.end), service.encoding()));
    out.set(result, "selectionRange",
            range_json(out, *at->text.locator, at->name.begin, at->name.end, service.encoding()));
    out.set(result, "data", data);
    return result;
}

/// What an item's `data` names, in the folder's current snapshot, and in the buffer first where the
/// file is open.
std::optional<Symbol> find_item(Service& service, const rpc::JsonValue& item,
                                const std::stop_token& stop) {
    const rpc::JsonValue data = item.require("data");
    const std::string_view folder_uri = data.require("folder").as_string();
    const auto folders = service.folders().all();
    const auto folder = std::ranges::find(
        folders, folder_uri, [](const FolderPtr& each) { return std::string_view(each->uri); });
    if (folder == folders.end()) {
        return std::nullopt;
    }
    const std::string_view path = data.require("path").as_string();
    const ViewPtr view = open_view(service, **folder, path);
    const indexer::SnapshotPtr snap = (*folder)->snapshot(stop);
    const auto file = snap ? snap->file_index(path) : std::nullopt;
    if (!data.field("qualifiedName").present()) {
        return file || view ? std::optional(Symbol{.folder = *folder,
                                                   .snap = snap,
                                                   .view = view,
                                                   .name = {},
                                                   .module = file.value_or(kNone)})
                            : std::nullopt;
    }
    if (view && view->language() != nullptr) {
        const Asked ask(service, view, Context{*folder, std::string(path), snap, file}, stop);
        const auto def = named_by(data, ask.facts);
        return def == kNone ? std::nullopt
                            : std::optional(ask.symbol(
                                  def, true, std::string(ask.facts.str(ask.facts.defs.name[def]))));
    }
    // Not where the editor shows a text of no language: nothing in that is a definition.
    if (file && !snap->files()[*file]->is_config() &&
        (view == nullptr || view->content() == snap->files()[*file]->content)) {
        const auto def = named_by(data, snap->files()[*file]->extracted->facts());
        if (def != kNone) {
            return symbol_for_row(service, *folder, snap, snap->rows_of_file(*file)[def], true,
                                  stop);
        }
    }
    return std::nullopt;
}

rpc::MutVal calls(Service& service, rpc::RequestContext& context, bool incoming) {
    rpc::MutDoc& out = context.out();
    const auto symbol = find_item(service, context.params().require("item"), context.stop());
    if (!symbol) {
        return out.null();
    }
    Places places(service);
    rpc::MutVal list = out.array();
    for (const Call& call : incoming ? callers(service, places, *symbol, context.stop())
                                     : callees(service, places, *symbol, context.stop())) {
        context.throw_if_cancelled();
        rpc::MutVal end = item(service, out, places, call.end, context.stop());
        if (end == nullptr) {
            continue;
        }
        rpc::MutVal ranges = out.array();
        if (const Places::Text* text = call.text ? &*call.text : nullptr) {
            for (const auto& span : call.at) {
                out.push(ranges,
                         range_json(out, *text->locator, span.begin, span.end, service.encoding()));
            }
        }
        rpc::MutVal entry = out.object();
        out.set(entry, incoming ? "from" : "to", end);
        out.set(entry, "fromRanges", ranges);
        out.push(list, entry);
    }
    return list;
}

rpc::MutVal types(Service& service, rpc::RequestContext& context, bool super) {
    rpc::MutDoc& out = context.out();
    const auto symbol = find_item(service, context.params().require("item"), context.stop());
    if (!symbol) {
        return out.null();
    }
    Places places(service);
    rpc::MutVal list = out.array();
    for (const Symbol& end : super ? bases_of(service, *symbol, context.stop())
                                   : built_on(service, *symbol, context.stop())) {
        if (rpc::MutVal it = item(service, out, places, end, context.stop())) {
            out.push(list, it);
        }
    }
    return list;
}

rpc::MutVal prepare(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::uint32_t offset = request_offset(context, *view, service.encoding());
    const auto cursor = cursor_at(*view, view->facts(context.stop()), offset);
    rpc::MutDoc& out = context.out();
    if (!cursor) {
        return out.null();
    }
    Places places(service);
    rpc::MutVal list = out.array();
    for (const Symbol& symbol : resolve(service, view, *cursor, context.stop())) {
        // Of what a function declares for itself, a function or a type.
        const bool defined = symbol.row != kNoRow || (symbol.view && symbol.def != kNone &&
                                                      (!symbol.local || may_be_called(symbol)));
        if (rpc::MutVal it =
                defined ? item(service, out, places, symbol, context.stop()) : nullptr) {
            out.push(list, it);
        }
        if (symbol.certain) {
            break;
        }
    }
    return list;
}

/// Every symbol, as far as `limit` goes: what the code uses most first, what stands beside code or
/// in files that rank lower last.
std::vector<indexer::SearchHit> every_symbol(const indexer::IndexSnapshot& snap,
                                             std::size_t limit) {
    const auto& table = snap.symbols();
    const auto lower = indexer::ranked_lower(snap);
    std::vector<bool> last(snap.files().size());
    for (std::size_t f = 0; lower && f < last.size(); ++f) {
        last[f] = lower(snap.files()[f]->path);
    }
    std::vector<indexer::SearchHit> hits;
    for (Row row = 0; row < table.size(); ++row) {
        if (table.live(row)) {
            const float used = table.pr_score[row];
            const bool behind =
                last[snap.row_file(row)] || analysis::index::beside_code(table, row);
            hits.push_back({row, behind ? -1.0F / (1.0F + used) : used}); // below every other
        }
    }
    const auto best =
        std::next(hits.begin(), static_cast<std::ptrdiff_t>(std::min(limit, hits.size())));
    std::ranges::partial_sort(hits, best, {}, [&](const indexer::SearchHit& hit) {
        return std::tuple(-hit.score, table.path(hit.row), table.start_line[hit.row]);
    });
    hits.erase(best, hits.end());
    return hits;
}

rpc::MutVal workspace_symbols(Service& service, rpc::RequestContext& context) {
    const std::string_view query = context.params().require("query").as_string();
    constexpr std::size_t limit = 100;

    struct Hit {
        FolderPtr folder;
        indexer::SnapshotPtr snap;
        indexer::SearchHit hit;
    };

    std::vector<Hit> hits;
    for (const FolderPtr& folder : service.folders().all()) {
        if (auto snap = folder->snapshot(context.stop())) {
            for (const auto& hit : query.empty() ? every_symbol(*snap, limit)
                                                 : indexer::search(*snap, query, limit)) {
                hits.push_back({folder, snap, hit});
            }
        }
    }
    std::stable_sort(hits.begin(), hits.end(),
                     [](const Hit& a, const Hit& b) { return a.hit.score > b.hit.score; });
    rpc::MutDoc& out = context.out();
    rpc::MutVal list = out.array();
    Places places(service);
    for (std::size_t i = 0; i < hits.size() && i < limit; ++i) {
        context.throw_if_cancelled();
        const Hit& h = hits[i];
        const Symbol symbol =
            symbol_for_row(service, h.folder, h.snap, h.hit.row, true, context.stop());
        const auto at = place(places, symbol, context.stop());
        if (!at) {
            continue;
        }
        const auto& table = h.snap->symbols();
        rpc::MutVal info = out.object();
        out.set(info, "name", out.string(table.name(h.hit.row)));
        out.set(info, "kind", out.integer(symbol_kind(table.kind[h.hit.row])));
        out.set(info, "location", location_of(out, *at, service.encoding()));
        if (const Row parent = table.parent[h.hit.row]; parent != kNoRow) {
            out.set(info, "containerName", out.string(table.name(parent)));
        }
        out.push(list, info);
    }
    return list;
}

} // namespace

void advertise_hierarchy(rpc::MutDoc& out, rpc::MutVal capabilities) {
    out.set(capabilities, "workspaceSymbolProvider", out.boolean(true));
    out.set(capabilities, "callHierarchyProvider", out.boolean(true));
    out.set(capabilities, "typeHierarchyProvider", out.boolean(true));
}

void register_hierarchy(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_workspace_request(
        dispatcher, "workspace/symbol",
        [&service](rpc::RequestContext& c) { return workspace_symbols(service, c); });
    for (const char* method :
         {"textDocument/prepareCallHierarchy", "textDocument/prepareTypeHierarchy"}) {
        service.add_document_request(dispatcher, method, Tier::structure,
                                     [&service](rpc::RequestContext& c, const ViewPtr& v) {
                                         return prepare(service, c, v);
                                     });
    }
    service.add_workspace_request(
        dispatcher, "callHierarchy/incomingCalls",
        [&service](rpc::RequestContext& c) { return calls(service, c, true); });
    service.add_workspace_request(
        dispatcher, "callHierarchy/outgoingCalls",
        [&service](rpc::RequestContext& c) { return calls(service, c, false); });
    service.add_workspace_request(
        dispatcher, "typeHierarchy/supertypes",
        [&service](rpc::RequestContext& c) { return types(service, c, true); });
    service.add_workspace_request(
        dispatcher, "typeHierarchy/subtypes",
        [&service](rpc::RequestContext& c) { return types(service, c, false); });
}

} // namespace ulsp::lsp::detail
