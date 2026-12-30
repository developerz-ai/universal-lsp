#include "mcp/tools/rename_taken.hpp"

#include "engine/render/uses.hpp"
#include "index/taken_names.hpp"

#include <cstddef>

namespace ulsp::mcp::detail {

std::string taken_lines(const ToolEnv& env, indexer::Row row, const std::string& new_name,
                        std::span<const indexer::SitePlace> places) {
    constexpr std::size_t listed = 60;
    const auto& snap = *env.snap;
    std::string out;
    for (const auto other : snap.exact(new_name)) {
        if (snap.symbols().name(other) == new_name && snap.row_file(other) == snap.row_file(row) &&
            snap.symbols().parent[other] == snap.symbols().parent[row]) {
            out += "already defined there: " + node_line(snap, snap.row_node(other)) + "\n";
        }
    }
    auto scan = name_scan(env, listed);
    scan.expired = [&env] { return env.deadline.stop().stop_requested(); };
    const auto taken = indexer::taken_names(snap, snap.row_node(row), places, new_name, scan);
    if (!taken.empty()) {
        out += "`" + new_name + "` is something else there too, and one of them hides the other (" +
               std::to_string(taken.size()) + "):\n" + render::use_lines(snap, taken, listed) +
               "fix: choose another name, or rename those first\n";
    }
    return out;
}

} // namespace ulsp::mcp::detail
