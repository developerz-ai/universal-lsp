#include "mcp/tools/kept_edits.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::mcp::detail {

std::size_t leave_kept(const indexer::IndexSnapshot& snap, const Keep& keep, edit::MovePlan& plan) {
    std::size_t left = 0;
    if (keep.empty()) {
        return left;
    }
    for (auto& each : plan.files) {
        const auto& path = snap.files()[each.file]->path;
        std::vector<std::size_t> ends; // of its lines
        for (auto at = each.text.find('\n'); at != std::string::npos;
             at = each.text.find('\n', at + 1)) {
            ends.push_back(at);
        }
        left += std::erase_if(each.edits, [&](const edit::TextEdit& e) {
            const auto before = std::ranges::lower_bound(ends, std::size_t{e.begin}) - ends.begin();
            return keep.covers(path, static_cast<std::uint32_t>(before) + 1);
        });
    }
    std::erase_if(plan.files, [](const auto& each) { return each.edits.empty(); });
    return left;
}

} // namespace ulsp::mcp::detail
