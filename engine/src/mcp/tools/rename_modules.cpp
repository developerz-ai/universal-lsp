#include "mcp/tools/rename_modules.hpp"

#include "engine/render/uses.hpp"
#include "index/module_spellings.hpp"
#include "index/name_subject.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <utility>

namespace ulsp::mcp::detail {

using How = indexer::ModuleSpelling::How;
using Kind = RenameSite::Kind;

namespace {

/// Moves to `otherwise` the places in `found` that write the end of the name alone. False when the
/// text of a file with one is null.
bool set_ends_aside(const ToolEnv& env, const RenameParams& params, std::string_view name,
                    const TextOf& text, SitesByPlace& found,
                    std::vector<indexer::NameUse>& otherwise) {
    for (auto at = found.begin(); at != found.end();) {
        const RenameSite& site = at->second;
        const auto* held = text(site.file);
        if (held == nullptr) {
            return false;
        }
        const auto code = std::string_view(*held).substr(site.begin);
        if (site.kind != Kind::unexplained || !site.as.empty() || code.starts_with(name)) {
            ++at;
            continue;
        }
        if (!params.keep.covers(env.snap->files()[site.file]->path, site.line)) {
            otherwise.push_back({site.file, site.begin, site.begin, site.line - 1, site.code});
        }
        at = found.erase(at);
    }
    return true;
}

} // namespace

bool spell_modules(const ToolEnv& env, const RenameParams& params, std::uint32_t node,
                   bool searched, const TextOf& text, SitesByPlace& found,
                   std::vector<indexer::NameUse>& otherwise,
                   std::vector<indexer::NameUse>& hidden) {
    if (!searched && env.deadline.passed()) {
        return true;
    }
    const auto& t = env.snap->symbols();
    const auto row = env.snap->graph().ref(node).row;
    if (row == indexer::kNoIndex) {
        return true;
    }
    if (t.language(row) != "elixir") {
        return indexer::module_part(*env.snap, row).empty() ||
               set_ends_aside(env, params, t.name(row), text, found, otherwise);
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
