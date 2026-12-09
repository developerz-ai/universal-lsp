// L3 rename: the definition plus every reference the resolver proved means
// it, with open documents edited at their buffer positions. Anything only
// guessed — a candidate edge, a heuristic receiver, a same-name fallback, a
// use found lexically — makes the rename refuse with the sites listed: an
// editor rename has no `include_candidates`, and a wrong rename is silent
// damage (the MCP `rename` tool shares the same reference sites).
#include "engine/index/reference_sites.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <map>

namespace ulsp::lsp::detail {
namespace {

constexpr std::string_view seam = "lsp rename";

bool identifier(std::string_view s) {
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s.front())) != 0) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return std::isalnum(u) != 0 || c == '_' || c == '$' || u >= 0x80U;
    });
}

[[noreturn]] void refuse(std::string problem, std::string fix) {
    throw rpc::RpcError(rpc::ErrorCode::request_failed, std::string(seam), std::move(problem),
                        std::move(fix));
}

struct Target {
    Cursor cursor;
    Symbol symbol;
};

/// The one proven definition under the cursor, or a refusal saying why not.
Target target(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::uint32_t offset = request_offset(context, *view, service.encoding());
    const auto cursor = cursor_at(*view, view->facts(context.stop()), offset);
    if (!cursor) {
        refuse("there is no identifier at the cursor", "place the cursor on a symbol's name");
    }
    std::vector<Symbol> symbols = resolve(service, view, *cursor, context.stop());
    if (symbols.empty()) {
        refuse("`" + cursor->name + "` resolves to no definition",
               "rename at a definition, or wait for the index (ulsp/settle)");
    }
    if (!symbols.front().certain) {
        refuse("rename of `" + cursor->name + "` refused: it reaches " +
                   std::to_string(symbols.size()) +
                   " definition(s) only through candidate edges the index did not prove; "
                   "nothing was changed",
               "rename from the definition itself");
    }
    if (symbols.size() > 1 && symbols[1].certain) {
        refuse("rename of `" + cursor->name + "` refused: it means " +
                   std::to_string(symbols.size()) + " definitions; nothing was changed",
               "rename from the definition itself");
    }
    if (!symbols.front().snap && symbols.front().def != kNone) {
        refuse("`" + cursor->name + "` is not in the workspace index, so its uses are unknown",
               "save the file inside a workspace folder and retry after ulsp/settle");
    }
    const auto& symbol = symbols.front();
    if (symbol.snap && symbol.row != kNoRow &&
        indexer::is_python_parameter(*symbol.snap, symbol.row)) {
        refuse("Python parameter rename is unavailable: the index can miss reads in the body",
               "rename the parameter and its uses manually");
    }
    return {*cursor, std::move(symbols.front())};
}

std::string where(const Site& site) {
    const auto at = site.text.locator->position(site.span.begin, text::PositionEncoding::utf8);
    return site.text.uri + ":" + std::to_string(at.line + 1);
}

rpc::MutVal prepare(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const Target t = target(service, context, view);
    rpc::MutDoc& out = context.out();
    rpc::MutVal result = out.object();
    out.set(result, "range",
            range_json(out, view->locator(), t.cursor.begin, t.cursor.end, service.encoding()));
    out.set(result, "placeholder", out.string(t.cursor.name));
    return result;
}

rpc::MutVal rename(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::string new_name(context.params().require("newName").as_string());
    const Target t = target(service, context, view);
    if (!identifier(new_name) || new_name == t.cursor.name) {
        throw core::ProtocolError(std::string(seam),
                                  "newName \"" + new_name + "\" is not a new identifier",
                                  "send an identifier different from \"" + t.cursor.name + "\"");
    }
    Places places(service);
    const std::vector<Site> sites = references(service, places, t.symbol, true, context.stop());
    std::vector<const Site*> unproven;
    for (const Site& site : sites) {
        const std::string_view text = site.text.locator->text();
        const bool spelled =
            site.span.end <= text.size() &&
            text.substr(site.span.begin, site.span.end - site.span.begin) == t.cursor.name;
        if (!site.certain || !spelled) {
            unproven.push_back(&site);
        }
    }
    if (!unproven.empty()) {
        std::string list;
        for (std::size_t i = 0; i < unproven.size() && i < 10; ++i) {
            list += (i == 0 ? "" : ", ") + where(*unproven[i]);
        }
        refuse("rename of `" + t.cursor.name + "` refused: " + std::to_string(unproven.size()) +
                   " of " + std::to_string(sites.size()) +
                   " references are not proven to mean this symbol (" + list +
                   (unproven.size() > 10 ? ", ..." : "") + "); nothing was changed",
               "edit those sites by hand, or use the MCP rename tool with include_candidates");
    }
    rpc::MutDoc& out = context.out();
    std::map<std::string, rpc::MutVal> edits;
    for (const Site& site : sites) {
        rpc::MutVal& list = edits[site.text.uri];
        if (list == nullptr) {
            list = out.array();
        }
        rpc::MutVal edit = out.object();
        out.set(edit, "range",
                range_json(out, *site.text.locator, site.span.begin, site.span.end,
                           service.encoding()));
        out.set(edit, "newText", out.string(new_name));
        out.push(list, edit);
    }
    rpc::MutVal changes = out.object();
    for (const auto& [uri, list] : edits) {
        out.set(changes, uri, list);
    }
    rpc::MutVal result = out.object();
    out.set(result, "changes", changes);
    return result;
}

} // namespace

void advertise_rename(rpc::MutDoc& out, rpc::MutVal capabilities) {
    rpc::MutVal options = out.object();
    out.set(options, "prepareProvider", out.boolean(true));
    out.set(capabilities, "renameProvider", options);
}

void register_rename(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_document_request(
        dispatcher, "textDocument/prepareRename", Tier::structure,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return prepare(service, c, v); });
    service.add_document_request(
        dispatcher, "textDocument/rename", Tier::structure,
        [&service](rpc::RequestContext& c, const ViewPtr& v) { return rename(service, c, v); });
}

} // namespace ulsp::lsp::detail
