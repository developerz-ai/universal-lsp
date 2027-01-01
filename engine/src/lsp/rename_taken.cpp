#include "lsp/rename_taken.hpp"

#include "index/side_by_side.hpp"
#include "index/taken_beside.hpp"
#include "lsp/alike_defs.hpp"
#include "lsp/asked.hpp"
#include "lsp/ends.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/unsaved_documents.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

/// Those that the index has, but for one that the editor shows no more.
void add_indexed(Service& service, const Symbol& symbol, const indexer::NameFamily& family,
                 const std::string& new_name, const std::stop_token& stop, Ends& out) {
    if (!symbol.snap || symbol.row == kNoRow || family.nodes.empty()) {
        return;
    }
    for (const auto& each : indexer::taken_beside(*symbol.snap, family.nodes, new_name)) {
        if (!each.one) {
            continue; // both may stand side by side
        }
        Symbol other = symbol_for_row(service, symbol.folder, symbol.snap, each.row, true, stop);
        if (!other.view || other.def != kNone) {
            out.add(std::move(other));
        }
    }
}

/// Those in the document of `symbol`, where that or one of them is typed and not saved.
void add_typed(Service& service, const Symbol& symbol, const std::string& new_name,
               const std::stop_token& stop, Ends& out) {
    if (!symbol.view || symbol.def == kNone) {
        return;
    }
    const auto called = symbol.view->declared(stop).called(new_name);
    if (called.empty()) {
        return;
    }
    const Asked ask(service, symbol.view, stop);
    for (const auto def : called) {
        Symbol other = ask.symbol(def, true, new_name);
        if ((symbol.row == kNoRow || other.row == kNoRow) &&
            indexer::hidden_in_one_scope(ask.facts, symbol.def, def)) {
            out.add(std::move(other));
        }
    }
}

/// Whether both are members of one type, which may have a part in the file of each: `partial class
/// Till`.
bool of_one_type(const Def& a, const Def& b) {
    if (!a.owner || !b.owner) {
        return false;
    }
    if (key_of(*a.owner) == key_of(*b.owner)) {
        return true;
    }
    const auto part = [](const Def& of) {
        const auto type = of.facts->defs.parent[of.def];
        return type != kNone &&
                       (of.facts->defs.modifiers[type] & analysis::extract::modifier::partial) != 0
                   ? of.facts->str(of.facts->defs.qualified_name[type])
                   : std::string_view{};
    };
    return !part(a).empty() && part(a) == part(b) && a.facts->package == b.facts->package;
}

/// Those that its type has in another file, where that or `symbol` is typed and not saved.
void add_typed_elsewhere(Service& service, Places& places, const Symbol& symbol,
                         const std::string& new_name, const std::stop_token& stop, Ends& out) {
    const auto snap = symbol.snap     ? symbol.snap
                      : symbol.folder ? symbol.folder->snapshot(stop)
                                      : nullptr;
    if (!snap || (symbol.row == kNoRow && (!symbol.view || symbol.def == kNone))) {
        return;
    }
    const std::string_view language = symbol.row != kNoRow
                                          ? snap->symbols().language(symbol.row)
                                          : std::string_view(symbol.view->facts(stop).language);
    std::optional<Def> own; // read for the first that has the name: most often nothing has
    const auto look = [&](Symbol other) {
        if (other.view && other.view == symbol.view) {
            return; // add_typed()
        }
        if (!own) {
            own = def_of(service, places, snap, symbol, stop);
        }
        const auto its =
            own && own->owner ? def_of(service, places, snap, other, stop) : std::nullopt;
        if (its && of_one_type(*own, *its) &&
            indexer::side_by_side({own->facts, own->def}, {its->facts, its->def}) ==
                indexer::SideBySide::hidden) {
            out.add(std::move(other));
        }
    };
    for (const auto& document : unsaved_documents(service, symbol.folder, *snap, language)) {
        if (document.view->language() == nullptr) {
            continue;
        }
        for (const auto def : document.view->declared(stop).called(new_name)) {
            Symbol other =
                asked_of(service, symbol.folder, snap, document, stop).symbol(def, true, new_name);
            if (symbol.row == kNoRow || other.row == kNoRow) {
                look(std::move(other));
            }
        }
    }
    if (symbol.row == kNoRow) {
        for_same_name_rows(*snap, new_name, language, [&](Row row) {
            look(symbol_for_row(service, symbol.folder, snap, row, true, stop));
            return true;
        });
    }
}

} // namespace

void refuse_taken(Service& service, Places& places, const std::vector<Symbol>& renamed,
                  const indexer::NameFamily& family, const std::string& new_name,
                  const std::stop_token& stop) {
    Ends found;
    if (!renamed.empty()) {
        add_indexed(service, renamed.front(), family, new_name, stop, found);
    }
    for (const Symbol& each : renamed) {
        add_typed(service, each, new_name, stop, found);
        add_typed_elsewhere(service, places, each, new_name, stop, found);
    }
    std::vector<std::string> lines;
    for (const Symbol& each : found.take()) {
        if (const auto at = place(places, each, stop)) {
            lines.push_back(line_in(at->text, at->name.begin));
        }
    }
    if (!lines.empty()) {
        refuse("rename of `" + renamed.front().name + "` refused: `" + new_name +
                   "` is something else there already (" + first_ten(lines) +
                   "), and one of the two would hide the other; nothing was changed",
               "choose another name, or rename those first; or use the MCP rename tool, whose keep "
               "says that this is meant");
    }
}

} // namespace ulsp::lsp::detail
