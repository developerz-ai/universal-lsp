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
#include "index/module_spellings.hpp"
#include "index/mutation_safety.hpp"
#include "lsp/asked.hpp"
#include "lsp/compared.hpp"
#include "lsp/ends.hpp"
#include "lsp/features.hpp"
#include "lsp/led_files.hpp"
#include "lsp/navigation.hpp"
#include "lsp/other_folders.hpp"
#include "lsp/rename_family.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_modules.hpp"
#include "lsp/rename_own_file.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/rename_short.hpp"
#include "lsp/rename_sites.hpp"
#include "lsp/rename_taken.hpp"
#include "lsp/rename_target.hpp"
#include "lsp/rename_unseen.hpp"
#include "lsp/unsaved_uses.hpp"
#include "lsp/workspace_edit.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <tuple>

namespace ulsp::lsp::detail {
namespace {

constexpr std::string_view seam = "lsp rename";

/// The language that `symbol` is written in, which the document `view` names.
std::string_view language_of(const Symbol& symbol, const DocView& view) {
    if (symbol.snap && symbol.row != kNoRow) {
        return symbol.snap->symbols().language(symbol.row);
    }
    const auto* language = symbol.view ? symbol.view->language() : view.language();
    return language != nullptr ? language->id() : std::string_view{};
}

/// What goes in place of each site's name.
std::vector<indexer::RenamedSpelling> new_texts(Service& service, const FilesByUri& files,
                                                const Symbol& symbol,
                                                const std::vector<Site>& sites,
                                                const std::string& new_name,
                                                const std::stop_token& stop) {
    std::vector<indexer::RenamedSpelling> out(sites.size(), indexer::RenamedSpelling{new_name});
    std::map<std::string_view, ViewPtr> views;
    for (std::size_t i = 0; i < sites.size(); ++i) {
        // `{ run }` of a text that the index does not answer for is a key as well.
        const auto [known, fresh] = views.try_emplace(sites[i].text.uri);
        if (fresh && !files.contains(sites[i].text.uri)) {
            known->second = service.documents().view(sites[i].text.uri);
        }
        const ViewPtr& view = known->second;
        const auto* names = view ? view->names(stop) : nullptr;
        const auto* use = names ? names->at(sites[i].span.begin) : nullptr;
        if (use != nullptr && use->position == sites[i].span.begin) {
            out[i].text = written(use->rename, symbol.name, new_name).text;
        }
    }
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

/// Where the places of file `file` that are in `sure`, which the index has, are by now: in a text
/// that was edited those that are written as they were.
std::set<std::uint32_t> still_sure(Service& service, const Symbol& symbol, std::uint32_t file,
                                   const std::set<std::pair<std::uint32_t, std::uint32_t>>& sure,
                                   const Site& in, const std::stop_token& stop) {
    const auto& record = symbol.snap->files()[file];
    const std::string_view text = in.text.locator->text();
    std::set<std::uint32_t> out;
    if (core::hash128(text) == record->content) {
        for (auto it = sure.lower_bound({file, 0}); it != sure.end() && it->first == file; ++it) {
            out.insert(it->second);
        }
        return out;
    }
    const ViewPtr open = open_view(service, *symbol.folder, record->path);
    if (!open || open->language() == nullptr || record->is_config()) {
        return out;
    }
    const auto compared = open->compared(record, stop);
    Asked ask(service, open, {symbol.folder, record->path, symbol.snap, file}, stop);
    const auto& facts = ask.facts;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto* were = facts.written(r) == symbol.name ? compared->as(r) : nullptr;
        if (were != nullptr && !ask.overloaded_anew(r) &&
            std::ranges::all_of(
                *were, [&](std::uint32_t begin) { return sure.contains({file, begin}); })) {
            out.insert(
                indexer::identifier_in(open->text(), facts.refs.range[r].bytes, symbol.name).begin);
        }
    }
    return out;
}

/// Where the family is used: a place that one of them proves is proven.
std::vector<Site> family_references(Service& service, Places& places, const FilesByUri& files,
                                    const RenameFamily& all, const std::optional<Local>& own,
                                    const std::stop_token& stop) {
    const Symbol& symbol = all.symbol;
    const auto& family = all.indexed;
    const auto symbols = all.all(service, stop);
    std::vector<std::vector<Site>> each;
    each.reserve(symbols.size() + 1);
    for (const Symbol& one : symbols) {
        each.push_back(references(service, places, one, true, stop));
    }
    settle_sites(service, files, symbols, own, each, stop);
    if (symbol.row == kNoRow) {
        each.push_back(uses_ahead(service, places, symbol, stop));
    }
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
    std::map<std::uint32_t, std::set<std::uint32_t>> now; // by file
    for (std::size_t k = 0; k < at.size(); ++k) {
        Site& site = sites[index[k]];
        const auto [known, fresh] = now.try_emplace(at[k].file);
        if (fresh) {
            known->second = still_sure(service, symbol, at[k].file, sure, site, stop);
        }
        site.certain = site.certain || known->second.contains(at[k].begin);
    }
    return sites;
}

/// What the text says of the name beside the index (index/name_uses.hpp). The scopes have
/// placed the uses of `own`, and of an open document its text those of `sites`, which no edge
/// explains where they were typed, and in the files `led` all of them (led_files.hpp).
indexer::NameUses text_uses(Service& service, const Symbol& symbol,
                            const std::set<std::uint32_t>& led, const std::optional<Local>& own,
                            const indexer::NameFamily& family, const std::vector<Site>& sites,
                            const std::stop_token& stop) {
    if (!symbol.snap || symbol.row == kNoRow) {
        return {};
    }
    std::set<std::pair<std::string_view, std::uint32_t>> placed;
    for (const Site& site : sites) {
        if (site.text.version) {
            placed.emplace(site.text.uri, site.span.begin);
        }
    }
    const std::size_t scoped = own ? own->uses().size() : 0;
    auto scan = name_scan(service, symbol, uses_named + scoped + placed.size(), stop);
    scan.again = true;
    scan.modules_told = true; // module_edits()
    scan.short_told = true;   // add_short()
    if (!led.empty()) {
        scan.settled = [&led](std::uint32_t file, std::uint32_t) { return led.contains(file); };
    }
    auto uses = indexer::family_uses(*symbol.snap, family, scan);
    std::erase_if(uses.unexplained, [&](const indexer::NameUse& use) {
        const auto uri = service.uri_for(*symbol.folder, symbol.snap->files()[use.file]->path);
        return own_use(own, uri, use.begin) != nullptr || placed.contains({uri, use.begin});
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
    std::set<std::pair<std::string, std::uint32_t>> settled;
    std::set<std::pair<std::uint32_t, std::uint32_t>> in_files;
    for (const auto* told : {&handed.follows, &handed.stays}) {
        for (const auto& use : *told) {
            settled.emplace(uri(use.file), use.begin);
            in_files.emplace(use.file, use.begin);
        }
    }
    if (!settled.empty()) {
        std::erase_if(sites, [&](const Site& site) {
            return settled.contains({site.text.uri, site.span.begin});
        });
        std::erase_if(uses.unexplained, [&](const indexer::NameUse& open) {
            return in_files.contains({open.file, open.begin});
        });
    }
    for (const auto& use : handed.follows) {
        if (const auto text = places.file(*symbol.folder, snap.files()[use.file]->path)) {
            sites.push_back({*text, {use.begin, use.end}, true, false, true});
            keys.along.emplace(uri(use.file), use.begin);
        }
    }
    for (const auto& use : handed.stays) {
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

rpc::MutVal prepare(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const auto t = rename_target(service, context, view);
    if (!t.symbol.local || t.symbol.local->shared) {
        // It overrides a library's method, or a file is found by it: whatever the new name.
        refuse_module_file(rename_family(service, t.symbol, context.stop()).symbol);
    }
    rpc::MutDoc& out = context.out();
    rpc::MutVal result = out.object();
    out.set(result, "range",
            range_json(out, view->locator(), t.cursor.begin, t.cursor.end, service.encoding()));
    out.set(result, "placeholder", out.string(t.cursor.name));
    return result;
}

rpc::MutVal rename(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const OpenTexts texts(service.documents());
    const auto& stop = context.stop();
    const std::string new_name(context.params().require("newName").as_string());
    const auto [cursor, target, snap] = rename_target(service, context, view);
    const auto module = target.snap && target.row != kNoRow
                            ? indexer::module_may_be_called(*target.snap, target.row, new_name)
                            : std::nullopt; // `Shop.Desk.Till`, of Elixir
    const auto language = language_of(target, *view);
    const bool word =
        indexer::rename_identifier(language, indexer::less_its_mark(cursor.name, new_name));
    const std::string bare(indexer::rename_identity(language, new_name)); // `class` of `@class`
    if (!module.value_or(word) || new_name == cursor.name) {
        throw core::ProtocolError(std::string(seam),
                                  "newName \"" + new_name + "\" is not a new identifier",
                                  "send an identifier different from \"" + cursor.name + "\"");
    }
    refuse_reserved(target, *view, new_name);
    Places places(service);
    if (target.local && !target.local->shared) {
        auto edits = rename_local(service, places, target, new_name, stop);
        refuse_broken(service, target, files_by_uri(service, target), edits, stop);
        return workspace_edit(service, context.out(), edits, texts);
    }
    const auto all = rename_family(service, target, stop);
    const Symbol& symbol = all.symbol;
    const auto& family = all.indexed;
    const auto own = own_local(service, symbol, stop);
    const auto renamed = all.all(service, stop);
    auto files = files_by_uri(service, symbol);
    std::set<std::uint32_t> led;
    if (!files.empty()) {
        for (const Symbol& each : renamed) {
            led.merge(led_files(service, each, symbol.snap, stop));
        }
    }
    for (const auto file : led) { // the index is not asked about those
        files.erase(service.uri_for(*symbol.folder, symbol.snap->files()[file]->path));
    }
    std::vector<Site> sites = family_references(service, places, files, all, own, stop);
    for (Site& site : sites) { // the name in `class_name: "Shop::Customer"`
        site.span = indexer::identifier_in(site.text.locator->text(), site.span, cursor.name);
    }
    auto uses = text_uses(service, symbol, led, own, family, sites, stop);
    add_along(places, symbol, uses, sites);
    const auto keys = hand_out(service, places, files, symbol, sites, uses, stop);
    leave_supers(service, places, symbol, family, sites, stop);
    add_trusted(places, files, symbol, sites);
    leave_proven_elsewhere(files, symbol, own, sites);
    auto edits = module_edits(service, places, symbol, new_name, sites, uses, stop);
    refuse_unproven(cursor.name, sites);
    refuse_shared_words(symbol, indexed_places(files, symbol, sites).places,
                        name_scan(service, symbol, 0, stop));
    refuse_unexplained(symbol, uses);
    refuse_accessors(symbol, family, uses);
    refuse_module_file(symbol);
    const auto file = rename_own_file(service, places, symbol, bare, stop);
    if (!keys.stay.contains({view->uri(), cursor.begin}) &&
        !writes(edits, view->uri(), cursor.begin)) {
        refuse_another(cursor, symbol, view->uri(), sites);
    }
    refuse_unseen(service, symbol, renamed, bare, stop);
    refuse_new_name(symbol, indexed_places(files, symbol, sites).places, bare,
                    name_scan(service, symbol, 0, stop));
    refuse_mangled(service, symbol, sites, bare, stop);
    refuse_taken(service, places, {renamed, family, sites, files}, bare, stop);
    const auto names = new_texts(service, files, symbol, sites, new_name, stop);
    edits.reserve(edits.size() + sites.size());
    for (std::size_t i = 0; i < sites.size(); ++i) { // before one that begins there
        if (const auto kept = names[i].kept) {
            edits.push_back({sites[i].text, {*kept, *kept}, symbol.name + " = "});
        }
    }
    for (std::size_t i = 0; i < sites.size(); ++i) {
        const auto* use = own_use(own, sites[i].text.uri, sites[i].span.begin);
        edits.push_back({sites[i].text, sites[i].span,
                         keys.along.contains({sites[i].text.uri, sites[i].span.begin}) ? new_name
                         : use == nullptr ? names[i].text
                                          : written(use->rename, cursor.name, new_name).text});
    }
    add_short(service, places, symbol, family, new_name, edits, stop);
    const EditedPlaces edited(edits);
    const auto stay = [&](const std::string& uri, std::uint32_t begin) {
        return keys.stay.contains({uri, begin});
    };
    for (const Symbol& each : renamed) {
        refuse_left(places, each, edited, stay, stop);
        for (const Symbol& twin : twins(service, each, stop)) {
            if (!deleted(places, twin, edited, stop)) {
                refuse_left(places, twin, edited, stay, stop);
            }
        }
    }
    auto elsewhere = edits_elsewhere(service, places, renamed, bare, stop);
    if (own) {
        check_scopes(*own, places.doc(own->view), bare, stop);
    }
    refuse_broken(service, symbol, files, edits, stop);
    // What was typed is told by the rows of one index, and asked of the folder more than once.
    if (!all.typed.empty() && !same_index(target.folder->snapshot(stop), snap)) {
        throw rpc::RpcError(rpc::ErrorCode::content_modified, std::string(seam),
                            "files were indexed while the answer was worked out; nothing was "
                            "changed",
                            "ask again");
    }
    if (snap) {
        refuse_written_since(service, *target.folder, *snap, symbol.name, edits);
    }
    const auto left = what_stays(service, symbol, uses, edited);
    std::ranges::move(elsewhere, std::back_inserter(edits));
    const auto out = workspace_edit(service, context.out(), edits, texts, file);
    show_info(service, left);
    return out;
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
