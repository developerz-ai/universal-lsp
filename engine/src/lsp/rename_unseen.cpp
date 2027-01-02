#include "lsp/rename_unseen.hpp"

#include "engine/core/hash.hpp"
#include "index/file_text.hpp"
#include "index/mutation_safety.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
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

std::string what_stays(Service& service, const Symbol& symbol, const indexer::NameUses& uses,
                       const EditedPlaces& edits) {
    constexpr std::size_t listed = 5;
    std::string out;
    const auto say = [&](std::string_view what, const std::vector<std::string>& places) {
        if (places.empty()) {
            return;
        }
        out += (out.empty() ? "" : "; ") + std::string(what) + " (";
        for (std::size_t i = 0; i < std::min(places.size(), listed); ++i) {
            out += (i == 0 ? "" : ", ") + places[i];
        }
        out += places.size() > listed ? " and others)" : ")";
    };
    const auto left = [&](const std::vector<indexer::NameUse>& some) {
        std::vector<std::string> places;
        for (const auto& use : some) {
            const auto& path = symbol.snap->files()[use.file]->path;
            if (!edits.any_in(service.uri_for(*symbol.folder, path), {use.begin, use.end})) {
                places.push_back(path + ":" + std::to_string(use.line + 1));
            }
        }
        return places;
    };
    say("in strings that spell it", left(uses.quoted));
    say("as a member of values that are taken to have another", left(uses.presumed));
    std::vector<std::string> files;
    for (const auto& file : uses.passed_over) {
        files.push_back(file.path);
    }
    say("in files that were not read and may have it", files);
    return out.empty() ? out : "`" + symbol.name + "` is renamed, and stays " + out;
}

void show_info(Service& service, const std::string& message) {
    if (message.empty()) {
        return;
    }
    constexpr std::int64_t info = 3; // MessageType of the protocol
    rpc::MutDoc out;
    rpc::MutVal params = out.object();
    out.set(params, "type", out.integer(info));
    out.set(params, "message", out.string("ulsp: " + message));
    service.server().notify("window/showMessage", out, params);
}

} // namespace ulsp::lsp::detail
