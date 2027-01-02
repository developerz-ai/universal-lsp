// L5: documentLink (each import whose module is a file here) and
// codeLens (how many places reference each definition: as many as
// `references` lists).
#include "engine/core/error.hpp"
#include "lsp/asked.hpp"
#include "lsp/features.hpp"
#include "lsp/imported.hpp"
#include "lsp/navigation.hpp"
#include "lsp/uses_of_many.hpp"

#include <algorithm>
#include <map>
#include <numeric>
#include <optional>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::graph::EdgeKind;

/// `./util`, `../a/b`, `pkg.mod`, `std::io`, `a/b` -> `util`, `a/b`, `pkg/mod`, ...
std::string module_path(std::string_view spec) {
    while (spec.starts_with("./") || spec.starts_with("../")) {
        spec.remove_prefix(spec.find('/') + 1);
    }
    std::string out;
    for (std::size_t i = 0; i < spec.size(); ++i) {
        if (spec.substr(i, 2) == "::") {
            out.push_back('/');
            ++i;
        } else {
            out.push_back(spec[i] == '.' ? '/' : spec[i]);
        }
    }
    return out;
}

/// `src/a/util.ts` names `a/util` (its path without extension ends with it).
bool names(std::string_view path, std::string_view module) {
    if (module.empty()) {
        return false;
    }
    std::string_view stem = path.substr(0, path.rfind('.'));
    if (stem.ends_with("/index") || stem.ends_with("/__init__") || stem.ends_with("/mod") ||
        stem.ends_with("/init")) {
        stem = stem.substr(0, stem.rfind('/'));
    }
    return stem == module ||
           (stem.ends_with(module) && stem[stem.size() - module.size() - 1] == '/');
}

rpc::MutVal links(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    rpc::MutDoc& out = context.out();
    rpc::MutVal list = out.array();
    const Context ctx = context_of(service, *view, context.stop());
    if (!ctx.snap) {
        return list;
    }
    const indexer::IndexSnapshot& snap = *ctx.snap;
    const FileFacts& facts = view->facts(context.stop());
    const auto link = [&](std::uint32_t import, const std::string& target) {
        const auto span = facts.imports.range[import].bytes;
        rpc::MutVal to = out.object();
        out.set(to, "range",
                range_json(out, view->locator(), span.begin, span.end, service.encoding()));
        out.set(to, "target", out.string(service.uri_for(*ctx.folder, target)));
        out.set(to, "tooltip", out.string(target));
        out.push(list, to);
    };
    std::vector<std::uint32_t> imports(facts.imports.size());
    std::iota(imports.begin(), imports.end(), std::uint32_t{0});
    if (const auto files = imported_files(service, ctx, *view, imports, context.stop())) {
        for (std::uint32_t i = 0; i < files->size(); ++i) {
            if (!(*files)[i].empty()) {
                link(i, (*files)[i]);
            }
        }
        return list;
    }
    if (!ctx.file) {
        return list; // it was never indexed: no edge is of it
    }
    // By the edges of the text that was indexed, as far as the import says the same path.
    std::vector<std::string> targets;
    for (const indexer::QueryEdge& e : snap.graph().out(snap.file_node(*ctx.file))) {
        const indexer::NodeRef& ref = snap.graph().ref(e.node);
        if (e.kind == EdgeKind::imports && ref.row == indexer::kNoIndex) {
            targets.push_back(snap.files()[ref.file]->path);
        }
    }
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        const std::string module = module_path(facts.str(facts.imports.spec[i]));
        const auto target = std::find_if(targets.begin(), targets.end(),
                                         [&](const std::string& t) { return names(t, module); });
        if (target != targets.end()) {
            link(i, *target);
        }
    }
    return list;
}

bool lensed(DefKind kind) noexcept {
    return analysis::extract::callable(kind) || analysis::extract::names_type(kind);
}

/// What the lens of each definition of the document counts: what `textDocument/references` at its
/// name lists. By the row of the definition.
std::map<std::uint32_t, std::size_t> counted(Service& service, Asked& ask) {
    const FileFacts& facts = ask.facts;
    std::vector<std::uint32_t> defs;
    std::vector<Symbol> symbols;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (!lensed(facts.defs.kind[d])) {
            continue;
        }
        const auto name = facts.defs.name_range[d].bytes;
        auto its =
            resolve(ask, {Cursor::Kind::definition, d, std::string(facts.str(facts.defs.name[d])),
                          name.begin, name.end, d});
        if (!its.empty()) {
            defs.push_back(d);
            symbols.push_back(std::move(its.front()));
        }
    }
    UsesOfMany many(service, ask.ctx.snap, symbols, ask.stop);
    std::map<std::uint32_t, std::size_t> out;
    std::optional<Places> places; // one file is read for all that it uses
    for (std::size_t i = 0; i < symbols.size(); ++i) {
        if (ask.stop.stop_requested()) {
            throw core::Cancelled("lsp codeLens", "stopped while uses were counted",
                                  "none: the request was cancelled");
        }
        // But not held for ever: thousands of files use what one of Kubernetes defines.
        constexpr std::size_t most_held = std::size_t{64} << 20U;
        if (!places || places->held() > most_held) {
            places.emplace(service);
        }
        out.emplace(defs[i], all_uses(service, *places, symbols[i], false, ask.stop, &many).size());
    }
    return out;
}

rpc::MutVal lenses(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    rpc::MutDoc& out = context.out();
    rpc::MutVal list = out.array();
    const auto& path = view->path();
    const auto hit = path ? service.folders().locate(*path) : std::nullopt;
    if (!hit || !hit->folder->lacks_after_catching_up(context.stop()).empty()) {
        return list; // counts come from the index, and of a part of it they are too low
    }
    Asked ask(service, view, context.stop());
    if (!ask.ctx.snap) {
        return list;
    }
    for (const auto& [def, count] : counted(service, ask)) {
        const auto name = ask.facts.defs.name_range[def].bytes;
        rpc::MutVal command = out.object();
        out.set(command, "title",
                out.string(std::to_string(count) + (count == 1 ? " reference" : " references")));
        out.set(command, "command", out.string(""));
        rpc::MutVal lens = out.object();
        out.set(lens, "range",
                range_json(out, view->locator(), name.begin, name.end, service.encoding()));
        out.set(lens, "command", command);
        out.push(list, lens);
    }
    return list;
}

} // namespace

void advertise_links(rpc::MutDoc& out, rpc::MutVal capabilities) {
    rpc::MutVal link = out.object();
    out.set(link, "resolveProvider", out.boolean(false));
    out.set(capabilities, "documentLinkProvider", link);
    rpc::MutVal lens = out.object();
    out.set(lens, "resolveProvider", out.boolean(false));
    out.set(capabilities, "codeLensProvider", lens);
}

void register_links(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_document_request(
        dispatcher, "textDocument/documentLink", Tier::structure,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return links(service, c, v); });
    service.add_document_request(
        dispatcher, "textDocument/codeLens", Tier::structure,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return lenses(service, c, v); });
}

} // namespace ulsp::lsp::detail
