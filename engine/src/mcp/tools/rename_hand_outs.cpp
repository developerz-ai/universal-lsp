#include "mcp/tools/rename_hand_outs.hpp"

#include "engine/render/uses.hpp"

#include <algorithm>

namespace ulsp::mcp::detail {

std::optional<RenamedKeys> follow_hand_outs(const indexer::IndexSnapshot& snap, std::uint32_t node,
                                            bool allowed, const Keep& keep,
                                            const indexer::NameScan& scan, const TextOf& text,
                                            std::vector<RenameSite>& sites) {
    using Kind = RenameSite::Kind;
    const auto place = [](const auto& at) { return std::pair(at.file, at.begin); };
    std::vector<indexer::SitePlace> written;
    for (const RenameSite& site : sites) {
        if (site.kind == Kind::proven ||
            (allowed && !keep.covers(snap.files()[site.file]->path, site.line))) {
            written.push_back({site.file, site.begin});
        }
    }
    auto handed = indexer::handed_out(snap, node, written, allowed, scan);
    RenamedKeys out;
    for (const auto& use : handed.follows) {
        if (text(use.file) == nullptr) {
            return std::nullopt;
        }
        const auto at = std::ranges::lower_bound(sites, place(use), {}, place);
        if (at == sites.end() || place(*at) != place(use)) {
            sites.insert(at, {use.file, use.begin, use.line + 1, Kind::proven, {}});
        } else {
            at->kind = Kind::proven;
        }
        out.along.insert(place(use));
    }
    std::erase_if(sites, [&](const RenameSite& site) {
        return std::ranges::find(handed.stays, place(site), place) != handed.stays.end();
    });
    for (RenameSite& site : sites) {
        if (site.kind != Kind::proven || !std::ranges::binary_search(handed.doubtful, site.file)) {
            continue;
        }
        const auto* written_in = text(site.file);
        if (written_in == nullptr) {
            return std::nullopt;
        }
        site.kind = Kind::candidate;
        site.code = line_at(*written_in, site.begin);
    }
    out.stays = std::move(handed.stays);
    return out;
}

std::string stays_lines(const indexer::IndexSnapshot& snap,
                        const std::vector<indexer::NameUse>& stays) {
    constexpr std::size_t listed = 5;
    return stays.empty()
               ? std::string()
               : "the name it is handed out by, which stays, for nothing here takes it (" +
                     std::to_string(stays.size()) + "):\n" + render::use_lines(snap, stays, listed);
}

} // namespace ulsp::mcp::detail
