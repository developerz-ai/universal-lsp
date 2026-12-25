// L3 rename: the definition plus every reference the resolver proved means
// it, with open documents edited at their buffer positions. Anything only
// guessed — a candidate edge, a heuristic receiver, a same-name fallback, a
// use found lexically — or not explained at all (a use of the name no edge
// covers) makes the rename refuse with the sites listed: an
// editor rename has no `allow_heuristic`, and a wrong rename is silent
// damage (the MCP `rename` tool shares the same reference sites). A type takes its
// constructors and the like along, a symbol its other definitions in the same scope
// (indexer::NameUses::along), and a method what it overrides and what overrides it
// (indexer::NameFamily).
#include "engine/core/hash.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/render/uses.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"
#include "lsp/rename_local.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <tuple>

namespace ulsp::lsp::detail {
namespace {

using analysis::parse::LocalNames;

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

/// What the scopes of its document say is at `begin` of `uri`, when that is `own`. No
/// text has to be read for it: the parameter of `constructor(private store: Store)` is a
/// local to whoever reads `store.trim()` alone, and it is the property too.
const LocalNames::Use* own_use(const std::optional<Local>& own, std::string_view uri,
                               std::uint32_t begin) {
    if (!own || own->view->uri() != uri) {
        return nullptr;
    }
    const auto* use = own->names->at(begin);
    return use != nullptr && use->variable == own->variable ? use : nullptr;
}

/// Whether a site is the name alone, as an edit needs it.
bool spelled(const Site& site, std::string_view name) {
    const std::string_view text = site.text.locator->text();
    return site.span.end <= text.size() &&
           text.substr(site.span.begin, site.span.end - site.span.begin) == name;
}

/// The sites in indexed files, as the index reads a place in them.
struct IndexedPlaces {
    std::vector<indexer::SitePlace> places;
    std::vector<std::size_t> site; // of each place, into the sites
};

IndexedPlaces indexed_places(Service& service, const Symbol& symbol,
                             const std::vector<Site>& sites) {
    IndexedPlaces out;
    if (!symbol.snap || symbol.row == kNoRow) {
        return out;
    }
    std::map<std::string, std::uint32_t, std::less<>> by_uri;
    for (std::uint32_t f = 0; f < symbol.snap->files().size(); ++f) {
        by_uri.emplace(service.uri_for(*symbol.folder, symbol.snap->files()[f]->path), f);
    }
    for (std::size_t i = 0; i < sites.size(); ++i) {
        const auto file = by_uri.find(sites[i].text.uri);
        if (file != by_uri.end() && spelled(sites[i], symbol.name)) {
            out.places.push_back({file->second, sites[i].span.begin, sites[i].certain});
            out.site.push_back(i);
        }
    }
    return out;
}

/// An edge speaks for a whole function: reads each site to tell `io.load` from the
/// `json.load` beside it (indexer::site_meanings), and drops what is another's.
void settle_sites(Service& service, const Symbol& symbol, const std::optional<Local>& own,
                  std::vector<Site>& sites, const std::stop_token& stop) {
    const auto [places, site] = indexed_places(service, symbol, sites);
    if (places.empty()) {
        return;
    }
    const auto meanings = indexer::site_meanings(*symbol.snap, symbol.snap->row_node(symbol.row),
                                                 places, name_scan(service, symbol, 0, stop));
    for (std::size_t k = site.size(); k-- > 0;) {
        const Site& place = sites[site[k]];
        if (place.declaration || own_use(own, place.text.uri, place.span.begin) != nullptr) {
            continue;
        }
        if (meanings[k] == indexer::SiteMeaning::other) {
            sites.erase(sites.begin() + static_cast<std::ptrdiff_t>(site[k]));
        } else if (meanings[k] != indexer::SiteMeaning::listed) {
            sites[site[k]].certain = meanings[k] == indexer::SiteMeaning::subject;
        }
    }
}

/// What goes in place of each site's name.
std::vector<std::string> new_texts(Service& service, const Symbol& symbol,
                                   const std::vector<Site>& sites, const std::string& new_name,
                                   const std::stop_token& stop) {
    std::vector<std::string> out(sites.size(), new_name);
    const auto [places, site] = indexed_places(service, symbol, sites);
    if (places.empty()) {
        return out;
    }
    auto spellings =
        indexer::renamed_spellings(*symbol.snap, symbol.snap->row_node(symbol.row), places,
                                   new_name, name_scan(service, symbol, 0, stop));
    for (std::size_t k = 0; k < site.size(); ++k) {
        out[site[k]] = std::move(spellings[k]);
    }
    return out;
}

constexpr std::size_t uses_named = 10;

/// The methods that are renamed with `symbol`, itself first; it alone where the index has none.
indexer::NameFamily family_of(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    if (!symbol.snap || symbol.row == kNoRow) {
        return {};
    }
    auto family = indexer::name_family(*symbol.snap, symbol.snap->row_node(symbol.row),
                                       name_scan(service, symbol, 0, stop));
    // A base that only may declare the method does not stop an editor: it would rename no
    // method of a class with a framework's base. The MCP tool, which can be told to go on, says so.
    const auto outside =
        std::ranges::find(family.outside, true, &indexer::NameFamily::Outside::said);
    if (outside != family.outside.end()) {
        const auto v = indexer::view(*symbol.snap, outside->node);
        refuse("rename of `" + symbol.name + "` refused: " + v.name + " (" + v.path + ":" +
                   std::to_string(v.line) + ") overrides a method of " +
                   (outside->base.empty() ? "a base" : "`" + outside->base + "`") +
                   " that is not indexed; nothing was changed",
               "keep the name, or use the MCP rename tool with allow_heuristic if no library "
               "declares it");
    }
    return family;
}

/// Where the family is used: a place that one of them proves is proven.
std::vector<Site> family_references(Service& service, Places& places, const Symbol& symbol,
                                    const std::optional<Local>& own,
                                    const indexer::NameFamily& family,
                                    const std::stop_token& stop) {
    std::vector<Site> sites = references(service, places, symbol, true, stop);
    settle_sites(service, symbol, own, sites, stop);
    for (std::size_t i = 1; i < family.nodes.size(); ++i) {
        const Symbol other =
            symbol_for_row(service, symbol.folder, symbol.snap,
                           symbol.snap->graph().ref(family.nodes[i]).row, true, stop);
        auto theirs = references(service, places, other, true, stop);
        settle_sites(service, other, std::nullopt, theirs, stop);
        sites.insert(sites.end(), theirs.begin(), theirs.end());
    }
    std::ranges::stable_sort(sites, {}, [](const Site& s) {
        return std::tuple(std::string_view(s.text.uri), s.span.begin, !s.declaration, !s.certain);
    });
    const auto repeats = std::ranges::unique(sites, {}, [](const Site& s) {
        return std::tuple(std::string_view(s.text.uri), s.span.begin);
    });
    sites.erase(repeats.begin(), repeats.end());
    if (family.together.size() < 2 || std::ranges::all_of(sites, &Site::certain)) {
        return sites;
    }
    // One reference that can mean several of them, whichever: the index tells, of the text it has.
    std::set<std::pair<std::uint32_t, std::uint32_t>> sure;
    for (const auto& site :
         indexer::family_sites(*symbol.snap, family, name_scan(service, symbol, 0, stop))) {
        if (site.certain) {
            sure.emplace(site.file, site.begin);
        }
    }
    const auto [at, index] = indexed_places(service, symbol, sites);
    std::map<std::uint32_t, bool> unchanged;
    for (std::size_t k = 0; k < at.size(); ++k) {
        Site& site = sites[index[k]];
        const auto [known, fresh] = unchanged.try_emplace(at[k].file, false);
        if (fresh) {
            known->second = core::hash128(site.text.locator->text()) ==
                            symbol.snap->files()[at[k].file]->content;
        }
        site.certain = site.certain || (known->second && sure.contains({at[k].file, at[k].begin}));
    }
    return sites;
}

/// What the text says of the name beside the index (index/name_uses.hpp). The scopes have
/// placed the uses of `own`.
indexer::NameUses text_uses(Service& service, const Symbol& symbol, const std::optional<Local>& own,
                            const indexer::NameFamily& family, const std::stop_token& stop) {
    if (!symbol.snap || symbol.row == kNoRow) {
        return {};
    }
    const std::size_t placed = own ? own->uses().size() : 0;
    auto scan = name_scan(service, symbol, uses_named + placed, stop);
    scan.again = true;
    auto uses = indexer::family_uses(*symbol.snap, family, scan);
    std::erase_if(uses.unexplained, [&](const indexer::NameUse& use) {
        const auto uri = service.uri_for(*symbol.folder, symbol.snap->files()[use.file]->path);
        return own_use(own, uri, use.begin) != nullptr;
    });
    return uses;
}

/// A type's constructors and the like, a symbol's other definitions in its scope, and the import
/// statements that take it, which are renamed with it.
void add_along(Places& places, const Symbol& symbol, const indexer::NameUses& uses,
               std::vector<Site>& sites) {
    for (const auto* proven : {&uses.along, &uses.taken}) {
        for (const auto& use : *proven) {
            if (const auto text =
                    places.file(*symbol.folder, symbol.snap->files()[use.file]->path)) {
                sites.push_back({*text, {use.begin, use.end}, true, false, true});
            }
        }
    }
    unique_sites(sites);
}

/// An editor renames nothing while the index cannot place a use of the name, nor one of two
/// definitions that may be of one symbol.
void refuse_unexplained(const Symbol& symbol, const indexer::NameUses& uses) {
    if (!uses.again.empty()) {
        std::string list;
        for (std::size_t i = 0; i < uses.again.size() && i < uses_named; ++i) {
            const auto& use = uses.again[i];
            list += (i == 0 ? "" : ", ") + symbol.snap->files()[use.file]->path + ":" +
                    std::to_string(use.line + 1);
        }
        refuse("rename of `" + symbol.name + "` refused: " + std::to_string(uses.again.size()) +
                   " place(s) of another definition that may be this symbol's (" + list +
                   (uses.again.size() > uses_named ? ", ..." : "") + "); nothing was changed",
               "use the MCP rename tool, whose allow_heuristic and keep say which of them to "
               "rename");
    }
    if (uses.unexplained.empty() && !uses.complete) {
        refuse("rename of `" + symbol.name +
                   "` refused: the search for other uses of the name did "
                   "not finish; nothing was changed",
               "retry, or use the MCP rename tool, whose allow_heuristic renames what was found");
    }
    if (!uses.unexplained.empty()) {
        refuse("rename of `" + symbol.name + "` refused: no edge explains " +
                   render::unexplained(*symbol.snap, uses, uses_named) + "; nothing was changed",
               "edit those lines by hand first, or use the MCP rename tool, whose allow_heuristic "
               "and keep say which of them to rename");
    }
}

/// `cart.getSize()` of Kotlin's `size`: named after it, in another language.
void refuse_accessors(const Symbol& symbol, const indexer::NameUses& uses) {
    if (!symbol.snap || symbol.row == kNoRow) {
        return;
    }
    const auto& snap = *symbol.snap;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sites; // file, line
    for (const auto& site : indexer::accessor_sites(snap, snap.row_node(symbol.row))) {
        sites.emplace_back(site.file, site.line);
    }
    if (uses.accessors) {
        std::ranges::transform(uses.elsewhere, std::back_inserter(sites),
                               [](const auto& use) { return std::pair(use.file, use.line); });
    }
    if (sites.empty()) {
        return;
    }
    std::string list;
    for (std::size_t i = 0; i < sites.size() && i < uses_named; ++i) {
        list += (i == 0 ? "" : ", ") + snap.files()[sites[i].first]->path + ":" +
                std::to_string(sites[i].second + 1);
    }
    refuse("rename of `" + symbol.name + "` refused: " + std::to_string(sites.size()) +
               " place(s) name it by an accessor of another language (" + list +
               (sites.size() > uses_named ? ", ..." : "") + "); nothing was changed",
           "edit those lines by hand first, or use the MCP rename tool, whose keep passes them");
}

/// A constructor or a destructor that is called what its type is stands for the type.
void name_types(Service& service, std::vector<Symbol>& symbols, Cursor& cursor,
                const std::stop_token& stop) {
    std::vector<Symbol> out;
    for (Symbol& symbol : symbols) {
        const bool indexed = symbol.snap && symbol.row != kNoRow && !symbol.local;
        const Row owner = indexed ? indexer::name_owner(*symbol.snap, symbol.row) : symbol.row;
        if (owner != symbol.row) {
            symbol =
                symbol_for_row(service, symbol.folder, symbol.snap, owner, symbol.certain, stop);
            if (cursor.name.ends_with(symbol.name)) { // `~Gate`
                cursor.begin = cursor.end - static_cast<std::uint32_t>(symbol.name.size());
                cursor.name = symbol.name;
            }
        }
        if (!indexed || std::ranges::find(out, owner, &Symbol::row) == out.end()) {
            out.push_back(std::move(symbol));
        }
    }
    symbols = std::move(out);
}

/// The one proven definition under the cursor, or a refusal saying why not.
Target target(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::uint32_t offset = request_offset(context, *view, service.encoding());
    auto cursor = cursor_at(*view, view->facts(context.stop()), offset);
    if (!cursor) {
        refuse("there is no identifier at the cursor", "place the cursor on a symbol's name");
    }
    std::vector<Symbol> symbols = resolve(service, view, *cursor, context.stop());
    name_types(service, symbols, *cursor, context.stop());
    if (symbols.empty()) {
        refuse("`" + cursor->name + "` resolves to no definition",
               "rename at a definition, or wait for the index (ulsp/settle)");
    }
    Symbol& first = symbols.front();
    if (!first.certain) {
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
    if (first.snap && first.row != kNoRow) {
        const auto& file = *first.snap->files()[first.snap->row_file(first.row)];
        if (std::ranges::binary_search(analysis::extract::titled_tests(file.extracted->surface()),
                                       first.snap->row_def(first.row))) {
            refuse("`" + first.name +
                       "` is a test, and its name the title it is written with, "
                       "which no code uses",
                   "edit the title where the test stands");
        }
    }
    if (first.local && !first.local->shared) {
        check_local_rename(service, first, context.stop());
        return {*cursor, std::move(first)};
    }
    if (first.param != kNone) {
        refuse("`" + cursor->name + "` names a parameter of what is called here",
               "rename it at the parameter");
    }
    if (!first.snap && first.def != kNone) {
        refuse("`" + cursor->name + "` is not in the workspace index, so its uses are unknown",
               "save the file inside a workspace folder and retry after ulsp/settle");
    }
    return {*cursor, std::move(first)};
}

std::string where(const Site& site) {
    const auto at = site.text.locator->position(site.span.begin, text::PositionEncoding::utf8);
    return site.text.uri + ":" + std::to_string(at.line + 1);
}

/// A `WorkspaceEdit`. Each document's edits are of one text of it: `documentChanges` says
/// which, so that a client that has another by now applies none of them.
rpc::MutVal workspace_edit(Service& service, rpc::MutDoc& out, const std::vector<Edit>& edits) {
    struct File {
        std::optional<std::int64_t> version;
        rpc::MutVal edits;
    };

    std::map<std::string, File> files;
    for (const Edit& edit : edits) {
        const auto [at, first] = files.try_emplace(edit.text.uri, File{edit.text.version, nullptr});
        if (first) {
            at->second.edits = out.array();
        } else if (at->second.version != edit.text.version) {
            throw rpc::RpcError(rpc::ErrorCode::content_modified, std::string(seam),
                                edit.text.uri + " was edited while the rename was worked out; "
                                                "nothing was changed",
                                "ask again");
        }
        rpc::MutVal item = out.object();
        out.set(item, "range",
                range_json(out, *edit.text.locator, edit.span.begin, edit.span.end,
                           service.encoding()));
        out.set(item, "newText", out.string(edit.replacement));
        out.push(at->second.edits, item);
    }
    rpc::MutVal result = out.object();
    if (!service.client().document_changes) {
        rpc::MutVal changes = out.object();
        for (const auto& [uri, file] : files) {
            out.set(changes, uri, file.edits);
        }
        out.set(result, "changes", changes);
        return result;
    }
    rpc::MutVal changes = out.array();
    for (const auto& [uri, file] : files) {
        rpc::MutVal document = out.object();
        out.set(document, "uri", out.string(uri));
        out.set(document, "version", file.version ? out.integer(*file.version) : out.null());
        rpc::MutVal change = out.object();
        out.set(change, "textDocument", document);
        out.set(change, "edits", file.edits);
        out.push(changes, change);
    }
    out.set(result, "documentChanges", changes);
    return result;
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
    if (t.symbol.local && !t.symbol.local->shared) {
        return workspace_edit(service, context.out(),
                              rename_local(service, places, t.symbol, new_name, context.stop()));
    }
    const auto own = own_local(service, t.symbol, context.stop());
    const auto family = family_of(service, t.symbol, context.stop());
    std::vector<Site> sites =
        family_references(service, places, t.symbol, own, family, context.stop());
    const auto uses = text_uses(service, t.symbol, own, family, context.stop());
    add_along(places, t.symbol, uses, sites);
    std::vector<const Site*> unproven;
    for (const Site& site : sites) {
        if (!site.certain || !spelled(site, t.cursor.name)) {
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
               "edit those sites by hand, or use the MCP rename tool with allow_heuristic");
    }
    refuse_unexplained(t.symbol, uses);
    refuse_accessors(t.symbol, uses);
    const auto texts = new_texts(service, t.symbol, sites, new_name, context.stop());
    std::vector<Edit> edits;
    edits.reserve(sites.size());
    for (std::size_t i = 0; i < sites.size(); ++i) {
        const auto* use = own_use(own, sites[i].text.uri, sites[i].span.begin);
        edits.push_back(
            {sites[i].text, sites[i].span,
             use == nullptr ? texts[i] : written(use->rename, t.cursor.name, new_name).text});
    }
    if (own) {
        check_scopes(*own, places.doc(own->view), new_name, context.stop());
    }
    return workspace_edit(service, context.out(), edits);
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
