#include "mcp/tools/rename_modules.hpp"

#include "engine/render/uses.hpp"
#include "index/module_spellings.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <utility>

namespace ulsp::mcp::detail {

using How = indexer::ModuleSpelling::How;
using Kind = RenameSite::Kind;

bool spell_modules(const ToolEnv& env, const RenameParams& params, std::uint32_t node,
                   const TextOf& text, SitesByPlace& found,
                   std::vector<indexer::NameUse>& otherwise,
                   std::vector<indexer::NameUse>& hidden) {
    if (env.deadline.passed()) {
        return true; // the search has not finished then, and nothing is written
    }
    const auto scan = name_scan_to_write(env, rename_limit);
    std::set<std::pair<std::uint32_t, std::uint32_t>> told;
    std::vector<indexer::NameUse> unwritten;
    for (auto& each : indexer::module_spellings(*env.snap, node, params.new_name, scan)) {
        auto& use = each.use;
        const std::pair place{use.file, use.begin};
        if (text(use.file) == nullptr) {
            return false;
        }
        told.insert(place);
        if (each.how == How::proven || each.how == How::unproven) {
            const auto kind = each.how == How::proven ? Kind::proven : Kind::unexplained;
            found.insert_or_assign(place, RenameSite{use.file, use.begin, use.line + 1, kind,
                                                     std::move(use.code), std::move(each.as),
                                                     std::move(each.now)});
            continue;
        }
        found.erase(place);
        if (!params.keep.covers(env.snap->files()[use.file]->path, use.line + 1)) {
            (each.how == How::taken ? hidden : unwritten).push_back(std::move(use));
        }
    }
    std::erase_if(otherwise, [&](const indexer::NameUse& use) {
        return told.contains({use.file, use.begin});
    });
    std::ranges::move(unwritten, std::back_inserter(otherwise));
    return true;
}

std::string hidden_lines(const indexer::IndexSnapshot& snap,
                         const std::vector<indexer::NameUse>& hidden, std::string_view new_name) {
    constexpr std::size_t listed = 60;
    return hidden.empty() ? std::string()
                          : "`" + std::string(new_name) +
                                "` is something else there too, and one of them hides the other (" +
                                std::to_string(hidden.size()) + "):\n" +
                                render::use_lines(snap, hidden, listed) +
                                "fix: choose another name, or rename those first\n";
}

std::string hidden_reason(std::size_t count, std::string_view new_name) {
    return "`" + std::string(new_name) + "` is something else at " + std::to_string(count) +
           (count == 1 ? " place" : " places");
}

std::string whole_name_line(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                            const std::string& new_name) {
    const std::string old_name(snap.symbols().name(row));
    const auto around = old_name.substr(0, std::min(old_name.rfind('.'), old_name.size()));
    const auto beside = around + "." + new_name;
    return around == old_name || new_name.find('.') != std::string::npos ||
                   !indexer::module_may_be_called(snap, row, beside).value_or(false)
               ? std::string()
               : "`" + new_name + "` is its whole name then: pass " + beside + " to keep it in " +
                     around + "\n";
}

} // namespace ulsp::mcp::detail
