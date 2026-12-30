#include "lsp/rename_modules.hpp"

#include "index/module_spellings.hpp"
#include "lsp/rename_refusals.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using How = indexer::ModuleSpelling::How;

std::string why(const indexer::ModuleSpelling& each, const std::string& new_name) {
    switch (each.how) {
    case How::unproven:
        return "`" + each.as + "` is not proven to mean it";
    case How::taken:
        return "`" + new_name + "` is something else already";
    default:
        return "`" + each.as + "` names it in another spelling, which no edit of the name follows";
    }
}

} // namespace

std::vector<Edit> module_edits(Service& service, Places& places, const Symbol& symbol,
                               const std::string& new_name, std::vector<Site>& sites,
                               indexer::NameUses& uses, const std::stop_token& stop) {
    std::vector<Edit> out;
    if (!symbol.snap || symbol.row == kNoRow) {
        return out;
    }
    const auto& snap = *symbol.snap;
    std::set<std::pair<std::string, std::uint32_t>> told;
    std::set<std::pair<std::uint32_t, std::uint32_t>> in_files;
    std::string refused;
    std::size_t count = 0;
    for (auto& each : indexer::module_spellings(snap, snap.row_node(symbol.row), new_name,
                                                name_scan(service, symbol, 0, stop))) {
        const auto& path = snap.files()[each.use.file]->path;
        const auto text = places.file(*symbol.folder, path);
        const bool there = text && each.use.end <= text->locator->text().size() &&
                           text->locator->text().substr(each.use.begin, each.as.size()) == each.as;
        if (each.how != How::proven || !there) {
            if (++count <= uses_named) {
                refused += (count == 1 ? "" : ", ") + path + ":" +
                           std::to_string(each.use.line + 1) + " (" +
                           (there || each.how != How::proven ? why(each, new_name)
                                                             : "the file has changed") +
                           ")";
            }
            continue;
        }
        told.emplace(text->uri, each.use.begin);
        in_files.emplace(each.use.file, each.use.begin);
        out.push_back({*text, {each.use.begin, each.use.end}, std::move(each.now)});
    }
    if (count != 0) {
        refuse("rename of `" + symbol.name + "` refused: " + std::to_string(count) +
                   " place(s) name it by less than its whole name, and cannot be renamed: " +
                   refused + (count > uses_named ? ", ..." : "") + "; nothing was changed",
               "edit those lines by hand first, or use the MCP rename tool, whose allow_heuristic "
               "and keep say what to do with them");
    }
    std::erase_if(
        sites, [&](const Site& site) { return told.contains({site.text.uri, site.span.begin}); });
    std::erase_if(uses.unexplained, [&](const indexer::NameUse& use) {
        return in_files.contains({use.file, use.begin});
    });
    return out;
}

bool writes(const std::vector<Edit>& edits, std::string_view uri, std::uint32_t begin) {
    return std::ranges::any_of(
        edits, [&](const Edit& edit) { return edit.text.uri == uri && edit.span.begin == begin; });
}

} // namespace ulsp::lsp::detail
