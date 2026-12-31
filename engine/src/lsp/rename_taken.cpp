#include "lsp/rename_taken.hpp"

#include "index/taken_beside.hpp"
#include "lsp/asked.hpp"
#include "lsp/ends.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_refusals.hpp"

#include <string>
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
