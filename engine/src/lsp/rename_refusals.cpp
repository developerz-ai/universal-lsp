#include "lsp/rename_refusals.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "engine/index/fixed_names.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/render/uses.hpp"
#include "index/contracts.hpp"
#include "index/module_file.hpp"
#include "index/reserved_words.hpp"
#include "lsp/features.hpp"
#include "lsp/rename_local.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

std::string where(const Site& site) {
    const auto at = site.text.locator->position(site.span.begin, text::PositionEncoding::utf8);
    return site.text.uri + ":" + std::to_string(at.line + 1);
}

std::string listed(const std::vector<const Site*>& sites) {
    std::string out;
    for (std::size_t i = 0; i < sites.size() && i < uses_named; ++i) {
        out += (i == 0 ? "" : ", ") + where(*sites[i]);
    }
    return out + (sites.size() > uses_named ? ", ..." : "");
}

/// What `new_name` makes of a definition that only its document has, to be read behind the name; ""
/// for one like any other. indexer::new_name asks the index the same.
std::string made_of(const Symbol& symbol, const std::string& new_name,
                    const std::stop_token& stop) {
    namespace modifier = analysis::extract::modifier;
    const DocView& view = *symbol.view;
    const FileFacts& facts = view.facts(stop);
    const auto& defs = facts.defs;
    const auto& language = *view.language();
    const auto type = defs.parent[symbol.def];
    if (type != kNone && analysis::extract::names_type(defs.kind[type]) &&
        analysis::extract::callable(defs.kind[symbol.def]) &&
        (defs.modifiers[symbol.def] & modifier::static_) == 0 &&
        language.constructs(new_name, facts.str(defs.name[type])) &&
        indexer::has_constructors(facts.language, defs.kind[type])) {
        return "is the language's name for the constructor of " +
               std::string(facts.str(defs.name[type])) + ", which no call of a method runs";
    }
    if (const auto contract = indexer::contract_of(language, facts, symbol.def, new_name);
        !contract.empty()) {
        return "is what `" + std::string(contract) +
               "` calls a method: code that does not write the name runs it";
    }
    const auto at = identifier_in(view.text(), defs.name_range[symbol.def].bytes, symbol.name);
    std::string text = view.text();
    text.replace(at.begin, at.end - at.begin, new_name);
    const ViewPtr with = edited(view, std::move(text), stop);
    const auto& now = with->facts(stop).defs;
    for (std::uint32_t d = 0; d < now.size(); ++d) {
        const auto& own = now.name_range[d].bytes;
        if (own.begin <= at.begin && at.begin < own.end &&
            (now.modifiers[d] & modifier::implicit) != 0) {
            return "is run by code that does not write its name (as `a == b` does, or what starts "
                   "a program)";
        }
    }
    return {};
}

/// How code at byte `at` of a file of Python writes `name`, which a class mangles: `_Till__load` in
/// one that is called `Till`, or `_Till`, and `__load` outside of any. The name of a class is none
/// of its code.
std::string mangled_at(const FileFacts& facts, std::uint32_t at, const std::string& name) {
    const auto& defs = facts.defs;
    for (auto def = enclosing_def(facts, at); def != kNone; def = defs.parent[def]) {
        const auto& own = defs.name_range[def].bytes;
        if (!analysis::extract::names_type(defs.kind[def]) || (own.begin <= at && at < own.end)) {
            continue;
        }
        auto type = facts.str(defs.name[def]);
        type.remove_prefix(std::min(type.find_first_not_of('_'), type.size()));
        return type.empty() ? name : "_" + std::string(type) + name;
    }
    return name;
}

} // namespace

bool spelled(const Site& site, std::string_view name) {
    const std::string_view text = site.text.locator->text();
    return site.span.end <= text.size() &&
           text.substr(site.span.begin, site.span.end - site.span.begin) == name;
}

void refuse(std::string problem, std::string fix) {
    throw rpc::RpcError(rpc::ErrorCode::request_failed, "lsp rename", std::move(problem),
                        std::move(fix));
}

void refuse_typed(const std::string& name, const std::vector<Symbol>& definitions) {
    if (definitions.empty()) {
        return;
    }
    std::string list;
    for (std::size_t i = 0; i < definitions.size() && i < uses_named; ++i) {
        const Symbol& each = definitions[i];
        list += i == 0 ? "" : ", ";
        if (each.view && each.def != kNone) {
            const auto begin = each.view->facts({}).defs.name_range[each.def].bytes.begin;
            const auto at = each.view->locator().position(begin, text::PositionEncoding::utf8);
            list += each.view->uri() + ":" + std::to_string(at.line + 1);
        } else {
            const auto v = indexer::view(*each.snap, each.snap->row_node(each.row));
            list += v.path + ":" + std::to_string(v.line);
        }
    }
    refuse("rename of `" + name + "` refused: " + std::to_string(definitions.size()) +
               " definition(s) of that name may go with it, of a text that is not saved or with "
               "one (" +
               list + (definitions.size() > uses_named ? ", ..." : "") + "); nothing was changed",
           "save the open files and retry, or edit them by hand first");
}

EditedPlaces::EditedPlaces(const std::vector<Edit>& edits) : edits_(edits) {
    for (const Edit& edit : edits) {
        spans_[edit.text.uri].push_back(edit.span);
    }
    for (auto& [uri, spans] : spans_) {
        std::ranges::sort(spans, {}, &analysis::extract::Span::begin);
        std::uint32_t end = 0;
        for (auto& span : spans) {
            end = span.end = std::max(span.end, end);
        }
    }
}

bool EditedPlaces::any_in(std::string_view uri, analysis::extract::Span span) const {
    const auto its = spans_.find(uri);
    if (its == spans_.end()) {
        return false;
    }
    const auto& spans = its->second;
    const auto behind =
        std::ranges::lower_bound(spans, span.end, {}, &analysis::extract::Span::begin);
    return behind != spans.begin() && std::prev(behind)->end > span.begin;
}

bool deleted(Places& places, const Symbol& twin, const EditedPlaces& edits,
             const std::stop_token& stop) {
    if (!twin.view || twin.view->language() == nullptr || place(places, twin, stop) ||
        !syntax_errors(*twin.view).empty()) { // it may stand in what is half typed
        return false;
    }
    const FileFacts& facts = twin.view->facts(stop);
    const auto named = twin.view->declared(stop).called(twin.name);
    return std::ranges::all_of(named, [&](std::uint32_t def) {
        return edits.any_in(twin.view->uri(), facts.defs.name_range[def].bytes);
    });
}

void refuse_left(Places& places, const Symbol& definition, const EditedPlaces& edits,
                 const std::function<bool(const std::string& uri, std::uint32_t begin)>& stay,
                 const std::stop_token& stop) {
    const auto at = place(places, definition, stop);
    if (!at) {
        const auto& snap = *definition.snap;
        std::vector<std::string> others; // of what is gone there is no line to look at
        for (const Edit& edit : edits.edits()) {
            auto line = line_in(edit.text, edit.span.begin);
            if (others.empty() || others.back() != line) {
                others.push_back(std::move(line));
            }
        }
        refuse("rename of `" + definition.name + "` refused: its definition in " +
                   snap.files()[snap.row_file(definition.row)]->path +
                   " is gone, or has another name in the text that the editor shows" +
                   (others.empty() ? "" : ", and these go with it: " + first_ten(others)) +
                   "; nothing was changed",
               "save that file and retry, or give the definition the name back");
    }
    const Places::Text& open = at->text;
    if (!edits.any_in(open.uri, at->name) && !stay(open.uri, at->name.begin)) {
        const auto line = open.locator->position(at->name.begin, text::PositionEncoding::utf8).line;
        refuse("rename of `" + definition.name +
                   "` refused: nothing would be written at its "
                   "definition (" +
                   open.uri + ":" + std::to_string(line + 1) + "); nothing was changed",
               "use the MCP rename tool, or edit the name by hand");
    }
}

void refuse_unproven(const std::string& name, const std::vector<Site>& sites) {
    std::vector<const Site*> unproven;
    std::vector<const Site*> otherwise;
    for (const Site& site : sites) {
        if (!site.certain) {
            unproven.push_back(&site);
        } else if (!spelled(site, name)) {
            otherwise.push_back(&site);
        }
    }
    if (!unproven.empty()) {
        refuse(
            "rename of `" + name + "` refused: " + std::to_string(unproven.size()) + " of " +
                std::to_string(sites.size()) + " references are not proven to mean this symbol (" +
                listed(unproven) + "); nothing was changed",
            std::ranges::any_of(unproven, [](const Site* s) { return s->text.version.has_value(); })
                ? "save the files that are open and retry, or edit those sites by hand"
                : "edit those sites by hand, or use the MCP rename tool with allow_heuristic");
    }
    if (!otherwise.empty()) {
        refuse(
            "rename of `" + name + "` refused: " + std::to_string(otherwise.size()) +
                " place(s) name it in another spelling (" + listed(otherwise) +
                "); nothing was changed",
            "edit those lines by hand first, or use the MCP rename tool, whose keep passes them");
    }
}

void refuse_shared_words(const Symbol& symbol, const std::vector<indexer::SitePlace>& places,
                         const indexer::NameScan& scan) {
    if (places.empty()) {
        return; // a symbol that is not indexed has no snapshot to ask
    }
    std::string list;
    std::size_t count = 0;
    indexer::SharedWords shared(*symbol.snap, scan);
    for (const auto& place : places) {
        if (!shared.has(place.file, place.begin)) {
            continue;
        }
        if (++count <= uses_named) {
            list += (count == 1 ? "" : ", ") + symbol.snap->files()[place.file]->path;
        }
    }
    if (count != 0) {
        refuse(
            "rename of `" + symbol.name + "` refused: " + std::to_string(count) +
                " place(s) name another method by the same word, as `delegate :total, to: "
                ":cart` does, or a class, as `factory :till` does (" +
                list + "); nothing was changed",
            "edit those lines by hand first, or use the MCP rename tool, whose keep passes them");
    }
}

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
    if (const auto& shut = uses.unreadable; uses.unexplained.empty() && !shut.empty()) {
        std::string list;
        for (std::size_t i = 0; i < shut.size() && i < uses_named; ++i) {
            list += (i == 0 ? "" : ", ") + shut[i].path + ": " + shut[i].reason;
        }
        refuse("rename of `" + symbol.name + "` refused: " + std::to_string(shut.size()) +
                   " path(s) cannot be read, and may use the name (" + list +
                   (shut.size() > uses_named ? ", ..." : "") + "); nothing was changed",
               "make it readable, or leave it out (`exclude` under [index] in ulsp.toml); or use "
               "the MCP rename tool, whose keep passes it");
    }
    if (uses.only_beside_unknown()) {
        refuse("rename of `" + symbol.name + "` refused: " + std::string(indexer::beside_unknown) +
                   "; nothing was changed",
               "rename it by hand, with what it may run instead of");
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

void refuse_accessors(const Symbol& symbol, const indexer::NameFamily& family,
                      const indexer::NameUses& uses) {
    if (!symbol.snap || symbol.row == kNoRow) {
        return;
    }
    const auto& snap = *symbol.snap;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sites; // file, line
    for (const auto& site : indexer::family_accessors(snap, family)) {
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

void refuse_module_file(const Symbol& symbol) {
    const auto its = symbol.snap && symbol.row != kNoRow
                         ? indexer::module_file(*symbol.snap, symbol.row)
                         : std::nullopt;
    if (its) {
        refuse("rename of `" + symbol.name + "` refused: `mod " + symbol.name +
                   ";` finds its file" +
                   (its->file ? " " + symbol.snap->files()[*its->file]->path : std::string()) +
                   " by that name, which this rename does not move; nothing was changed",
               its->alone ? "use the MCP rename tool, which renames the file too"
                          : "rename the file, its folder and the `mod` by hand, or use the MCP "
                            "rename tool for the names and move the file in the same change");
    }
}

void refuse_reserved(const Symbol& symbol, const DocView& view, const std::string& new_name) {
    using analysis::extract::DefKind;
    auto kind = DefKind::variable;
    const auto* language = view.language();
    if (symbol.snap && symbol.row != kNoRow) {
        const auto& file = *symbol.snap->files()[symbol.snap->row_file(symbol.row)];
        kind = file.extracted->surface().defs.kind[symbol.snap->row_def(symbol.row)];
        language = symbol.snap->languages().find(symbol.snap->symbols().language(symbol.row));
    } else if (symbol.view && symbol.def != kNone) {
        kind = symbol.view->facts({}).defs.kind[symbol.def];
        language = symbol.view->language();
    }
    if (language != nullptr && indexer::is_reserved(*language, new_name, kind)) {
        refuse(
            "rename of `" + symbol.name + "` refused: `" + new_name +
                "` is a word of the language itself, and nothing is called so there; nothing was "
                "changed",
            "choose another name");
    }
}

void refuse_new_name(const Symbol& symbol, const std::vector<indexer::SitePlace>& places,
                     const std::string& new_name, const indexer::NameScan& scan) {
    if (symbol.row == kNoRow && symbol.view && symbol.def != kNone) {
        if (const auto why = made_of(symbol, new_name, scan.stop); !why.empty()) {
            refuse("rename of `" + symbol.name + "` refused: `" + new_name + "` " + why +
                       "; nothing was changed",
                   "choose another name");
        }
        return;
    }
    const auto all = symbol.snap && symbol.row != kNoRow
                         ? indexer::new_name(*symbol.snap, symbol.row, new_name, places, scan)
                         : std::vector<indexer::NewName>{};
    if (all.empty()) {
        return;
    }
    const auto& made = all.front();
    std::string list;
    for (std::size_t i = 0; i < made.uses.size() && i < uses_named; ++i) {
        const auto& use = made.uses[i];
        list += (i == 0 ? " (" : ", ") + symbol.snap->files()[use.file]->path + ":" +
                std::to_string(use.line + 1);
    }
    list += made.uses.size() > uses_named ? ", ...)" : list.empty() ? "" : ")";
    refuse("rename of `" + symbol.name + "` refused: `" + new_name + "` " + made.why + list +
               "; nothing was changed",
           made.fix + (made.may_be_meant
                           ? ", or use the MCP rename tool, whose keep says that this is meant"
                           : ""));
}

void refuse_mangled(Service& service, const Symbol& symbol, const std::vector<Site>& sites,
                    const std::string& new_name, const std::stop_token& stop) {
    const bool fresh = symbol.row == kNoRow;
    const bool mangles = new_name.starts_with("__") && !new_name.ends_with("__") &&
                         new_name.find_first_not_of('_') != std::string::npos;
    const auto language = !fresh        ? symbol.snap->symbols().language(symbol.row)
                          : symbol.view ? std::string_view(symbol.view->facts(stop).language)
                                        : std::string_view{};
    const auto own = std::ranges::find(sites, true, &Site::declaration);
    if (!mangles || language != "python" || own == sites.end()) {
        return;
    }
    std::map<std::string_view, ViewPtr> views;
    const auto written = [&](const Site& site) {
        ViewPtr& view = views[site.text.uri];
        view = view ? view : service.documents().view(site.text.uri);
        return mangled_at(view->facts(stop), site.span.begin, new_name);
    };
    const auto here = written(*own);
    std::vector<const Site*> outside;
    for (const Site& site : sites) {
        if ((fresh || site.text.version) && written(site) != here) {
            outside.push_back(&site);
        }
    }
    if (!outside.empty()) {
        const auto type = std::string_view(here).substr(0, here.size() - new_name.size());
        refuse("rename of `" + symbol.name + "` refused: `" + new_name + "` is " +
                   (type.empty() ? "another name in every class, and one uses it"
                                 : "`" + here + "` to all but the code of " +
                                       std::string(type.substr(1)) + ", and it is used outside") +
                   " (" + listed(outside) + "); nothing was changed",
               "choose a name that they see");
    }
}

void refuse_unreadable(const Folder& folder, const indexer::IndexSnapshot& snap,
                       std::string_view family, const std::string& name) {
    const auto& all = snap.status().unreadable;
    if (all == nullptr) {
        return;
    }
    const auto& languages = snap.languages();
    std::string list;
    std::size_t count = 0;
    for (const auto& [path, reason, language] : *all) {
        const bool may = language.empty() || languages.family(language) == family; // "": who knows
        if (may && ++count <= uses_named) {
            list += count == 1 ? "" : ", ";
            list += path;
            list += ": ";
            list += reason;
        }
    }
    if (count != 0) {
        refuse("rename of `" + name + "` refused: " + std::to_string(count) + " path(s) of " +
                   folder.uri + " cannot be read, and may take the name from this folder (" + list +
                   (count > uses_named ? ", ..." : "") + "); nothing was changed",
               "make it readable, or leave it out (`exclude` under [index] in that folder's "
               "ulsp.toml)");
    }
}

void refuse_another(const Cursor& cursor, const Symbol& symbol, std::string_view uri,
                    const std::vector<Site>& sites) {
    const bool written = std::ranges::any_of(sites, [&](const Site& site) {
        return site.text.uri == uri && site.span.begin <= cursor.begin &&
               cursor.begin < site.span.end;
    });
    if (cursor.kind != Cursor::Kind::definition && cursor.name == symbol.name && !written) {
        refuse("rename of `" + cursor.name +
                   "` refused: the one at the cursor is not the one of that name that is known "
                   "here; nothing was changed",
               "rename from the definition itself");
    }
}

} // namespace ulsp::lsp::detail
