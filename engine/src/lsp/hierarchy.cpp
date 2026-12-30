// L3 over the relationship graph: workspace/symbol (the index's ranked
// search), callHierarchy/* and typeHierarchy/*. A hierarchy item carries
// `data` naming its folder, file and qualified name, so the follow-up
// request finds it again in whatever snapshot is current by then.
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/file_refs.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"
#include "lsp/unsaved.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string_view>

namespace ulsp::lsp::detail {
namespace {

using analysis::graph::EdgeKind;

bool type_edge(EdgeKind kind) noexcept {
    return kind == EdgeKind::extends || kind == EdgeKind::extends_candidate ||
           kind == EdgeKind::implements;
}

struct Node {
    FolderPtr folder;
    indexer::SnapshotPtr snap;
    std::uint32_t node = 0; // dense
};

/// A hierarchy item for a dense node (a definition, or a file's top level).
rpc::MutVal item(Service& service, rpc::MutDoc& out, Places& places, const Node& n,
                 const std::stop_token& stop) {
    const indexer::IndexSnapshot& snap = *n.snap;
    const indexer::NodeRef& ref = snap.graph().ref(n.node);
    const std::string& path = snap.files()[ref.file]->path;
    rpc::MutVal data = out.object();
    out.set(data, "folder", out.string(n.folder->uri));
    out.set(data, "path", out.string(path));
    rpc::MutVal result = out.object();
    if (ref.row == indexer::kNoIndex) {
        const auto text = places.file(*n.folder, path);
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
    const Symbol symbol = symbol_for_row(service, n.folder, n.snap, ref.row, true, stop);
    const auto at = place(places, symbol, stop);
    if (!at) {
        return nullptr;
    }
    out.set(data, "qualifiedName", out.string(snap.symbols().qualified_name(ref.row)));
    out.set(result, "name", out.string(snap.symbols().name(ref.row)));
    out.set(result, "kind", out.integer(symbol_kind(snap.symbols().kind[ref.row])));
    out.set(result, "detail", out.string(snap.symbols().qualified_name(ref.row)));
    out.set(result, "uri", out.string(at->text.uri));
    out.set(result, "range",
            range_json(out, *at->text.locator, std::min(at->whole.begin, at->name.begin),
                       std::max(at->whole.end, at->name.end), service.encoding()));
    out.set(result, "selectionRange",
            range_json(out, *at->text.locator, at->name.begin, at->name.end, service.encoding()));
    out.set(result, "data", data);
    return result;
}

/// The node an item's `data` names, in the folder's current snapshot.
std::optional<Node> find_item(Service& service, const rpc::JsonValue& item,
                              const std::stop_token& stop) {
    const rpc::JsonValue data = item.require("data");
    const std::string_view folder_uri = data.require("folder").as_string();
    for (const FolderPtr& folder : service.folders().all()) {
        if (folder->uri != folder_uri) {
            continue;
        }
        indexer::SnapshotPtr snap = folder->snapshot(stop);
        if (!snap) {
            return std::nullopt;
        }
        const auto file = snap->file_index(data.require("path").as_string());
        if (!file) {
            return std::nullopt;
        }
        const rpc::JsonValue qname = data.field("qualifiedName");
        if (!qname.present()) {
            return Node{folder, snap, snap->file_node(*file)};
        }
        for (const Row row : snap->rows_of_file(*file)) {
            if (snap->symbols().qualified_name(row) == qname.as_string()) {
                return Node{folder, snap, snap->row_node(row)};
            }
        }
        return std::nullopt;
    }
    return std::nullopt;
}

/// What a call of a node runs, and the names it is written by: its own, and for a constructor
/// those of the types it makes.
struct Called {
    std::vector<std::uint32_t> nodes;
    std::set<std::string_view> names;
};

Called called(const indexer::IndexSnapshot& snap, std::uint32_t node, indexer::FileRefs& read) {
    Called out;
    auto all = indexer::types_made_by(snap, node, read.constructors());
    all.push_back(node);
    for (const auto each : all) {
        if (const auto row = snap.graph().ref(each).row; row != indexer::kNoIndex) {
            out.names.insert(snap.symbols().name(row));
            const auto twins = snap.graph().entity(each);
            out.nodes.insert(out.nodes.end(), twins.begin(), twins.end());
        }
    }
    return out;
}

struct Uses {
    std::optional<Places::Text> text; // none: the file is gone from the disk
    std::vector<analysis::extract::Span> spans;
    bool gone = false; // there were some, and a buffer that is not saved has none of them
};

/// Where `source` (a definition or file top level) uses what `used` is, by `name`, one of its:
/// where that is proven, or for want of any such place where it may be. In a buffer that is not
/// what was indexed both (live_uses).
Uses uses_in(Service& service, Places& places, indexer::FileRefs& read, const Node& n,
             std::uint32_t source, const Called& used, std::string_view name,
             indexer::EdgeProof edge, const std::stop_token& stop) {
    const indexer::IndexSnapshot& snap = *n.snap;
    const indexer::NodeRef& ref = snap.graph().ref(source);
    const std::string& path = snap.files()[ref.file]->path;
    std::vector<analysis::extract::Span> spans;
    const ViewPtr open = open_view(service, *n.folder, path);
    const bool shown = open && open->language() != nullptr;
    auto sites = indexer::sites_between(snap, source, used.nodes, name, edge, {}, &read);
    // An import brings the name in, and calls nothing.
    std::erase_if(sites, [&](const auto& s) { return s.import && ref.row != indexer::kNoIndex; });
    // Beside a call by its name what only reads that is none. Without one something else says it
    // is: Kotlin's `till.level` calls Java's `getLevel()`.
    const bool called =
        std::ranges::any_of(sites, std::logical_not{}, &indexer::ReferenceSite::reads);
    if (called) {
        std::erase_if(sites, [](const auto& site) { return site.reads; });
    }
    if (shown && open->content() != snap.files()[ref.file]->content) {
        const FileFacts& live = open->facts(stop);
        const std::uint32_t scope =
            ref.row == indexer::kNoIndex ? kNone : live_def(snap, ref.row, live);
        const auto written = std::ranges::find_if(used.nodes, [&](std::uint32_t each) {
            return snap.symbols().name(snap.graph().ref(each).row) == name;
        });
        const Symbol symbol =
            symbol_for_row(service, n.folder, n.snap, snap.graph().ref(*written).row, true, stop);
        for (const auto& use : live_uses(service, symbol, ref.file, *open, sites, stop)) {
            if (live.refs.enclosing[use.ref] == scope &&
                !(called && indexer::only_reads(live, use.ref))) {
                spans.push_back(identifier_in(open->text(), live.refs.range[use.ref].bytes, name));
            }
        }
        return {places.doc(open), spans, !sites.empty() && spans.empty()};
    }
    if (std::ranges::any_of(sites, &indexer::ReferenceSite::certain)) {
        std::erase_if(sites, [](const auto& site) { return !site.certain; });
    }
    const auto text = shown ? std::optional(places.doc(open)) : places.file(*n.folder, path);
    for (const auto& site : sites) {
        if (text) {
            spans.push_back(identifier_in(text->locator->text(), {site.begin, site.end}, name));
        }
    }
    return {text, spans};
}

rpc::MutVal calls(Service& service, rpc::RequestContext& context, bool incoming) {
    rpc::MutDoc& out = context.out();
    const auto n = find_item(service, context.params().require("item"), context.stop());
    if (!n) {
        return out.null();
    }
    const indexer::IndexSnapshot& snap = *n->snap;
    Places places(service);
    indexer::FileRefs read(
        snap); // the callers of a function stand together, as what one calls does
    std::map<std::uint32_t, indexer::EdgeProof> others; // by dense node, the surest edge
    for (const indexer::QueryEdge& e :
         incoming ? indexer::uses_of(snap, n->node) : snap.graph().entity_out(n->node)) {
        if (analysis::graph::is_call(e.kind)) {
            auto& proof = others.try_emplace(e.node, indexer::EdgeProof::guess).first->second;
            proof = std::max(proof, indexer::proof_of(e));
        }
    }
    const auto ours = incoming ? called(snap, n->node, read) : Called{};
    rpc::MutVal list = out.array();
    for (const auto& [other, proof] : others) {
        context.throw_if_cancelled();
        const Node node{n->folder, n->snap, other};
        rpc::MutVal entry = out.object();
        rpc::MutVal it = item(service, out, places, node, context.stop());
        if (it == nullptr) {
            continue;
        }
        // Incoming: where the caller calls us. Outgoing: where we call it.
        const std::uint32_t source = incoming ? other : n->node;
        const auto used = incoming ? ours : called(snap, other, read);
        if (used.names.empty()) {
            continue;
        }
        rpc::MutVal ranges = out.array();
        std::size_t written = 0;
        bool gone = false;
        for (const std::string_view name : used.names) {
            const auto found =
                uses_in(service, places, read, *n, source, used, name, proof, context.stop());
            gone = gone || found.gone;
            written += found.spans.size();
            if (!found.text) {
                continue;
            }
            const Locator& locator = *found.text->locator;
            for (const auto& span : found.spans) {
                out.push(ranges,
                         range_json(out, locator, span.begin, span.end, service.encoding()));
            }
        }
        if (gone && written == 0) {
            continue; // an edge of the text that was indexed, and no call by now
        }
        out.set(entry, incoming ? "from" : "to", it);
        out.set(entry, "fromRanges", ranges);
        out.push(list, entry);
    }
    return list;
}

rpc::MutVal types(Service& service, rpc::RequestContext& context, bool super) {
    rpc::MutDoc& out = context.out();
    const auto n = find_item(service, context.params().require("item"), context.stop());
    if (!n) {
        return out.null();
    }
    Places places(service);
    rpc::MutVal list = out.array();
    std::set<std::uint32_t> seen;
    for (const indexer::QueryEdge& e :
         super ? n->snap->graph().out(n->node) : n->snap->graph().in(n->node)) {
        if (type_edge(e.kind) && seen.insert(e.node).second) {
            if (rpc::MutVal it =
                    item(service, out, places, {n->folder, n->snap, e.node}, context.stop())) {
                out.push(list, it);
            }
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
        if (symbol.snap && symbol.row != kNoRow) {
            const Node n{symbol.folder, symbol.snap, symbol.snap->row_node(symbol.row)};
            if (rpc::MutVal it = item(service, out, places, n, context.stop())) {
                out.push(list, it);
            }
        }
        if (symbol.certain) {
            break;
        }
    }
    return list;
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
        if (auto snap = folder->snapshot(context.stop()); snap && !query.empty()) {
            for (const auto& hit : indexer::search(*snap, query, limit)) {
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
