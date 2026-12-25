#include "lsp/rename_refusals.hpp"

#include "engine/render/uses.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

void refuse(std::string problem, std::string fix) {
    throw rpc::RpcError(rpc::ErrorCode::request_failed, "lsp rename", std::move(problem),
                        std::move(fix));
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

} // namespace ulsp::lsp::detail
