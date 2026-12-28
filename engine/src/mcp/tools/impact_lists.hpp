// The lists of an `impact` answer: a share of it for each, and how many more there are where one
// ends before its last. A long list of dependents is told by file, each path once.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_IMPACT_LISTS_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_IMPACT_LISTS_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/queries.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::mcp {

/// A line for each of `items` while they take at most `room` bytes, and then how many more there
/// are, with `rest`: how to get them.
template <class Items, class Line>
std::string some_of(const Items& items, std::size_t room, const std::string& rest, Line&& line) {
    std::string out;
    std::size_t listed = 0;
    for (const auto& item : items) {
        const std::string next = "- " + line(item) + "\n";
        if (out.size() + next.size() > room) {
            out.append("- ... ").append(std::to_string(items.size() - listed));
            return out.append(" more").append(rest).append("\n");
        }
        out += next;
        ++listed;
    }
    return out;
}

/// The files of the change and of what depends on it, in `room` bytes. Of a long list those with
/// the most dependents come first, with how many each has.
std::string file_lines(const indexer::IndexSnapshot& snap, const indexer::Impact& im,
                       std::size_t room);

/// The dependents as the answer lists them, the certain ones first.
class Dependents {
public:
    Dependents(const indexer::IndexSnapshot& snap, const indexer::Impact& im);

    std::size_t size() const noexcept { return items_.size(); }

    std::size_t certain() const noexcept { return certain_; }

    /// The line of item `at`, on a page that starts at `begin`.
    std::string line(std::size_t at, std::size_t begin) const;

private:
    std::pair<bool, std::uint32_t> group(const indexer::ImpactItem& item) const {
        return {item.heuristic, snap_.graph().ref(item.node).file};
    }

    const indexer::IndexSnapshot& snap_;
    std::vector<indexer::ImpactItem> items_;
    bool by_file_;
    std::size_t certain_ = 0;
    std::map<std::pair<bool, std::uint32_t>, std::size_t> count_;
};

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_IMPACT_LISTS_HPP
