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
#include "index/mutation_safety.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/rename_sites.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <set>
#include <tuple>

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

struct Target {
    Cursor cursor;
    Symbol symbol;
};

/// What goes in place of each site's name.
std::vector<std::string> new_texts(Service& service, const FilesByUri& files, const Symbol& symbol,
                                   const std::vector<Site>& sites, const std::string& new_name,
                                   const std::stop_token& stop) {
    std::vector<std::string> out(sites.size(), new_name);
    const auto [places, site] = indexed_places(files, symbol, sites);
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
std::vector<Site> family_references(Service& service, Places& places, const FilesByUri& files,
                                    const Symbol& symbol, const std::optional<Local>& own,
                                    const indexer::NameFamily& family,
                                    const std::stop_token& stop) {
    std::vector<Symbol> symbols{symbol};
    for (std::size_t i = 1; i < family.nodes.size(); ++i) {
        symbols.push_back(symbol_for_row(service, symbol.folder, symbol.snap,
                                         symbol.snap->graph().ref(family.nodes[i]).row, true,
                                         stop));
    }
    std::vector<std::vector<Site>> each;
    each.reserve(symbols.size());
    for (const Symbol& one : symbols) {
        each.push_back(references(service, places, one, true, stop));
    }
    settle_sites(service, files, symbols, own, each, stop);
    std::vector<Site> sites;
    for (auto& theirs : each) {
        std::ranges::move(theirs, std::back_inserter(sites));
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
    const auto [at, index] = indexed_places(files, symbol, sites);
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

/// The keys that hand a symbol out, by document and offset.
struct Keys {
    std::set<std::pair<std::string, std::uint32_t>> along; // renamed with it
    std::set<std::pair<std::string, std::uint32_t>> stay;
};

/// Where files hand it out by its name (indexer::handed_out): the key goes along, and is written as
/// `new_texts` would not, or it stays, and who takes it in no way known is not proven to.
Keys hand_out(Service& service, Places& places, const FilesByUri& files, const Symbol& symbol,
              std::vector<Site>& sites, indexer::NameUses& uses, const std::stop_token& stop) {
    Keys keys;
    const auto written = indexed_places(files, symbol, sites).places;
    if (written.empty()) {
        return keys;
    }
    const auto& snap = *symbol.snap;
    const auto uri = [&](std::uint32_t file) {
        return service.uri_for(*symbol.folder, snap.files()[file]->path);
    };
    const auto handed = indexer::handed_out(snap, snap.row_node(symbol.row), written, false,
                                            name_scan(service, symbol, 0, stop));
    // What the edges and the search say of those places is answered by it.
    const auto settle = [&](const indexer::NameUse& use) {
        std::erase_if(sites, [&, of = uri(use.file)](const Site& site) {
            return site.text.uri == of && site.span.begin == use.begin;
        });
        std::erase_if(uses.unexplained, [&](const indexer::NameUse& open) {
            return open.file == use.file && open.begin == use.begin;
        });
    };
    for (const auto& use : handed.follows) {
        settle(use);
        if (const auto text = places.file(*symbol.folder, snap.files()[use.file]->path)) {
            sites.push_back({*text, {use.begin, use.end}, true, false, true});
            keys.along.emplace(uri(use.file), use.begin);
        }
    }
    for (const auto& use : handed.stays) {
        settle(use);
        keys.stay.emplace(uri(use.file), use.begin);
    }
    unique_sites(sites);
    for (const auto file : handed.doubtful) {
        for (Site& site : sites) {
            site.certain = site.certain && site.text.uri != uri(file);
        }
    }
    return keys;
}

/// Takes out what goes along by itself: Ruby's bare `super` in a method that is renamed with this
/// one (indexer::says_otherwise).
void leave_supers(Service& service, Places& places, const Symbol& symbol,
                  const indexer::NameFamily& family, std::vector<Site>& sites,
                  const std::stop_token& stop) {
    const auto super = [](const Site& site) { return spelled(site, "super"); };
    if (symbol.name == "super" || !symbol.snap || symbol.row == kNoRow ||
        std::ranges::none_of(sites, super)) {
        return;
    }
    std::set<std::pair<std::string, std::uint32_t>> along;
    for (const auto& site :
         indexer::family_sites(*symbol.snap, family, name_scan(service, symbol, 0, stop))) {
        const auto& path = symbol.snap->files()[site.file]->path;
        const auto text = places.file(*symbol.folder, path);
        if (text && !indexer::says_otherwise(*symbol.snap, family, site, text->locator->text())) {
            along.emplace(service.uri_for(*symbol.folder, path), site.begin);
        }
    }
    std::erase_if(sites, [&](const Site& site) {
        return super(site) && along.contains({site.text.uri, site.span.begin});
    });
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

/// The one proven definition under the cursor, or a refusal saying why not. `prepareRename` asks
/// this alone: what no new name can pass is refused here.
Target target(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const std::uint32_t offset = request_offset(context, *view, service.encoding());
    auto cursor = cursor_at(*view, view->facts(context.stop()), offset);
    if (!cursor) {
        refuse("there is no identifier at the cursor", "place the cursor on a symbol's name");
    }
    // `@fresh` is no identifier, and a bare word in its place is a local variable.
    if (cursor->name.starts_with('@') && view->facts(context.stop()).language == "ruby") {
        refuse("rename of `" + cursor->name +
                   "` refused: `attr_reader` and its like read an "
                   "instance variable by another name; nothing was changed",
               "edit the places that `references` lists, and the `attr_` lines of its class");
    }
    std::vector<Symbol> symbols = resolve(service, view, *cursor, context.stop());
    name_types(service, symbols, *cursor, context.stop());
    if (symbols.empty()) {
        refuse("`" + cursor->name + "` resolves to no definition",
               "rename at a definition, or wait for the index (ulsp/settle)");
    }
    Symbol& first = symbols.front();
    const FileFacts& facts = view->facts(context.stop());
    if (first.name != cursor->name &&
        std::ranges::any_of(facts.imports.bound_names,
                            [&](const auto& bound) { return facts.str(bound) == cursor->name; })) {
        refuse("`" + cursor->name + "` is what an import calls `" + first.name +
                   "` in this file; nothing was changed",
               "edit the import and the uses here by hand, or rename `" + first.name + "` itself");
    }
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
        if (indexer::runs_unnamed(*first.snap, first.row)) {
            refuse("`" + first.name +
                       "` is run by code that does not write its name (as `a == b` "
                       "does), and that is not looked for",
                   "write a function of the new name beside it, and edit the uses you know");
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
    if (t.symbol.view && t.symbol.def != kNone && t.symbol.view->language()) {
        const auto& doc = *t.symbol.view;
        if (const auto reason = indexer::mutation_hook(
                *doc.language(), {doc.facts(context.stop()), t.symbol.def, doc.uri(), doc.text()},
                new_name, context.stop())) {
            refuse(reason->message(), "edit the declaration and its dependent code together");
        }
    }
    const bool local_only = t.symbol.local && !t.symbol.local->shared;
    const auto family =
        local_only ? indexer::NameFamily{} : family_of(service, t.symbol, context.stop());
    if (t.symbol.snap && t.symbol.row != kNoRow) {
        if (const auto reason = indexer::mutation_blocker(
                *t.symbol.snap, t.symbol.row, new_name,
                name_scan(service, t.symbol, 0, context.stop()), family.nodes)) {
            refuse(reason->message(), "edit the declaration and its dependent code together");
        }
    }
    if (local_only) {
        return workspace_edit(service, context.out(),
                              rename_local(service, places, t.symbol, new_name, context.stop()));
    }
    const auto own = own_local(service, t.symbol, context.stop());
    const auto files = files_by_uri(service, t.symbol);
    std::vector<Site> sites =
        family_references(service, places, files, t.symbol, own, family, context.stop());
    for (Site& site : sites) { // the name in `class_name: "Shop::Customer"`
        site.span = indexer::identifier_in(site.text.locator->text(), site.span, t.cursor.name);
    }
    auto uses = text_uses(service, t.symbol, own, family, context.stop());
    add_along(places, t.symbol, uses, sites);
    const auto keys = hand_out(service, places, files, t.symbol, sites, uses, context.stop());
    leave_supers(service, places, t.symbol, family, sites, context.stop());
    leave_proven_elsewhere(files, t.symbol, own, sites);
    refuse_unproven(t.cursor.name, sites);
    refuse_shared_words(t.symbol, indexed_places(files, t.symbol, sites).places);
    refuse_unexplained(t.symbol, uses);
    refuse_accessors(t.symbol, family, uses);
    if (!keys.stay.contains({view->uri(), t.cursor.begin})) {
        refuse_another(t.cursor, t.symbol, view->uri(), sites);
    }
    const auto texts = new_texts(service, files, t.symbol, sites, new_name, context.stop());
    std::vector<Edit> edits;
    edits.reserve(sites.size());
    for (std::size_t i = 0; i < sites.size(); ++i) {
        const auto* use = own_use(own, sites[i].text.uri, sites[i].span.begin);
        edits.push_back({sites[i].text, sites[i].span,
                         keys.along.contains({sites[i].text.uri, sites[i].span.begin}) ? new_name
                         : use == nullptr                                              ? texts[i]
                                          : written(use->rename, t.cursor.name, new_name).text});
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
