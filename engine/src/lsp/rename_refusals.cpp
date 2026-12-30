#include "lsp/rename_refusals.hpp"

#include "engine/render/uses.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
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
        refuse("rename of `" + name + "` refused: " + std::to_string(unproven.size()) + " of " +
                   std::to_string(sites.size()) +
                   " references are not proven to mean this symbol (" + listed(unproven) +
                   "); nothing was changed",
               "edit those sites by hand, or use the MCP rename tool with allow_heuristic");
    }
    if (!otherwise.empty()) {
        refuse(
            "rename of `" + name + "` refused: " + std::to_string(otherwise.size()) +
                " place(s) name it in another spelling (" + listed(otherwise) +
                "); nothing was changed",
            "edit those lines by hand first, or use the MCP rename tool, whose keep passes them");
    }
}

void refuse_shared_words(const Symbol& symbol, const std::vector<indexer::SitePlace>& places) {
    if (places.empty()) {
        return; // a symbol that is not indexed has no snapshot to ask
    }
    std::string list;
    std::size_t count = 0;
    indexer::SharedWords shared(*symbol.snap);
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

void refuse_another(const Cursor& cursor, const Symbol& symbol, std::string_view uri,
                    const std::vector<Site>& sites) {
    const bool written = std::ranges::any_of(sites, [&](const Site& site) {
        return site.text.uri == uri && site.span.begin == cursor.begin;
    });
    if (cursor.kind == Cursor::Kind::reference && cursor.name == symbol.name && !written) {
        refuse("rename of `" + cursor.name +
                   "` refused: the one at the cursor is not the one of that name that is known "
                   "here; nothing was changed",
               "rename from the definition itself");
    }
}

} // namespace ulsp::lsp::detail
