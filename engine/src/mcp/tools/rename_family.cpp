#include "mcp/tools/rename_family.hpp"

#include "engine/index/queries.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::mcp::detail {
namespace {

constexpr std::size_t listed = 20;

/// "- line" of each of `count`, the first few.
template <class Line>
std::string list(std::string_view title, std::size_t count, const Line& line) {
    std::string out = std::string(title) + " (" + std::to_string(count) + "):\n";
    for (std::size_t i = 0; i < std::min(count, listed); ++i) {
        out += "- " + line(i) + "\n";
    }
    return count <= listed ? out : out + "- +" + std::to_string(count - listed) + " more\n";
}

/// `` `Port`, a base of Fake.step (src/fake.ts:3) ``.
std::string base_of(const indexer::IndexSnapshot& snap, const indexer::NameFamily::Outside& each) {
    const auto v = indexer::view(snap, each.node);
    return (each.base.empty() ? "a base" : "`" + each.base + "`, a base") + " of " + v.name + " (" +
           v.path + ":" + std::to_string(v.line) + ")";
}

} // namespace

std::string renamed_with_it(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family) {
    return family.nodes.size() < 2
               ? std::string()
               : list("renamed with it, one overrides the other", family.nodes.size() - 1,
                      [&](std::size_t i) { return node_line(snap, family.nodes[i + 1]); });
}

std::string outside_lines(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family,
                          bool blocked) {
    if (family.outside.empty()) {
        return {};
    }
    const auto line = [&](std::size_t i) {
        const auto& each = family.outside[i];
        return base_of(snap, each) + (each.said ? ", and this overrides it" : "");
    };
    return list("not indexed, and may declare it", family.outside.size(), line) +
           (blocked
                ? "fix: a library calls the method by the name its base has: where none of these "
                  "declares it, allow_heuristic:true renames it\n"
                : "");
}

std::string outside_reason(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family) {
    return family.outside.empty()
               ? std::string()
               : base_of(snap, family.outside.front()) + ", is not indexed and " +
                     (family.outside.front().said ? "declares it" : "may declare it");
}

} // namespace ulsp::mcp::detail
