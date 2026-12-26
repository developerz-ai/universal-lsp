// What `relations` lists: the symbols some hops away from one, in one direction.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RELATIONS_WALK_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RELATIONS_WALK_HPP

#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::mcp {

struct Reached {
    std::uint32_t node = 0;
    std::uint32_t depth = 0;
    indexer::QueryEdge edge;
    /// No route of certain edges reaches it within the depth.
    bool uncertain = false;
    /// `overrides` goes both ways: this one is overridden, by the one it is reached from.
    bool base = false;
    std::uint32_t from = 0; // the node it is reached from
};

/// The directions that follow an edge from its end to its beginning.
bool incoming(std::string_view direction);

/// Breadth-first over the wanted edges; each node once, at its first depth.
struct Walk {
    std::vector<Reached> reached;
    /// `certain_only`: nodes only an uncertain edge reaches (not walked).
    std::size_t uncertain = 0;
};

/// `start`: the subject, with every place of a container. `group`: the definitions that the
/// question names together, `start` among them. What can mean each of them and nothing else uses
/// `start` for certain.
Walk walk(const indexer::IndexSnapshot& snap, indexer::SymbolNodes start,
          std::span<const std::uint32_t> group, std::string_view direction, std::uint32_t depth,
          bool certain_only);

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RELATIONS_WALK_HPP
