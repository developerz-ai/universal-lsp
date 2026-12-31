#include "lsp/rename_unseen.hpp"

#include "engine/core/hash.hpp"
#include "index/file_text.hpp"
#include "index/mutation_safety.hpp"
#include "lsp/rename_refusals.hpp"

#include <deque>
#include <optional>

namespace ulsp::lsp::detail {
namespace {

/// Refuses for the first thing that stands against it, where one does.
void refuse_for(const Symbol& symbol, const std::optional<indexer::MutationBlocker>& blocker) {
    if (blocker) {
        refuse("rename of `" + symbol.name + "` refused: " + blocker->message() +
                   "; nothing was changed",
               "edit the definition by hand, together with what goes by its name there");
    }
}

} // namespace

void refuse_unseen(Service& service, const Symbol& symbol, const std::vector<Symbol>& renamed,
                   const std::string& new_name, const std::stop_token& stop) {
    std::vector<Symbol> all = renamed;
    for (const Symbol& each : renamed) {
        for (Symbol& twin : twins(service, each, stop)) {
            all.push_back(std::move(twin));
        }
    }
    const auto scan = name_scan(service, symbol, 0, stop);
    std::deque<indexer::FileText> texts;
    std::deque<std::string> paths;
    std::vector<indexer::MutationDefinition> definitions;
    for (const Symbol& each : all) {
        const auto* record = each.snap && each.row != kNoRow
                                 ? each.snap->files()[each.snap->row_file(each.row)].get()
                                 : nullptr;
        if (each.view && each.def != kNone) {
            const auto& path = paths.emplace_back(
                record != nullptr ? record->path : context_of(service, *each.view, stop).relative);
            const indexer::MutationDefinition typed{each.view->facts(stop), each.def, path,
                                                    each.view->text()};
            if (const auto* language = each.view->language(); language != nullptr) {
                refuse_for(symbol, indexer::mutation_hook(*language, typed, new_name, stop));
            }
            definitions.push_back(typed);
        } else if (record != nullptr) {
            const auto& text = texts.emplace_back(scan, record->path);
            if (text.shown()) {
                continue; // the editor has the file, and no such definition in it
            }
            if (core::hash128(text.view()) != record->content) {
                refuse_for(symbol, indexer::MutationBlocker{"it changed since it was indexed, ask "
                                                            "again",
                                                            record->path, 1});
            }
            definitions.push_back({record->extracted->facts(), each.snap->row_def(each.row),
                                   record->path, text.view()});
        }
    }
    if (symbol.snap) {
        refuse_for(symbol, indexer::mutation_blocker(*symbol.snap, definitions, new_name, scan));
    }
}

} // namespace ulsp::lsp::detail
