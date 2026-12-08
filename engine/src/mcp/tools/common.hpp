// Shared by the tool sources: how a symbol is named on a line (always with
// its handle), how an uncertain edge says so, and the "not found" answer
// that offers the nearest matches instead of failing.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_COMMON_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_COMMON_HPP

#include "engine/index/queries.hpp"
#include "engine/mcp/tool_args.hpp"
#include "engine/mcp/tool_env.hpp"
#include "engine/render/source_block.hpp"
#include "engine/render/text_frame.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp::detail {

/// `kind name (path:line) #handle`; a file node is `file path`.
std::string node_line(const indexer::IndexSnapshot& snap, std::uint32_t node);

/// `path:line`, or the path alone for a file node.
std::string location(const indexer::IndexSnapshot& snap, std::uint32_t node);

/// "" for a resolved edge; else ` (heuristic)`, ` (candidate 1 of 3)`, ...
std::string provenance(const indexer::QueryEdge& edge);

/// Edges a change propagates along (not structure, not history).
bool dependency(analysis::graph::EdgeKind kind) noexcept;

bool is_test_path(std::string_view path);

/// The rows a `handle | name [file]` spec names, best first; empty: not found.
std::vector<indexer::Row> lookup(const indexer::IndexSnapshot& snap, std::string_view spec);

/// The answer for a spec that names nothing: nearest matches and the call
/// to make next. A normal result, not an error (ADR 0012).
render::Frame not_found(const indexer::IndexSnapshot& snap, std::string_view spec,
                        std::string_view tool);

/// One row a spec must name, or nullopt after filling `frame` with
/// not_found (or the ambiguity list when `unique` and several match).
std::optional<indexer::Row> one_symbol(const indexer::IndexSnapshot& snap, std::string_view spec,
                                       std::string_view tool, render::Frame& frame,
                                       bool unique = false);

/// The fence language for a file: its index language id.
std::string fence_language(const indexer::IndexSnapshot& snap, std::uint32_t file);

/// Files read once per answer, by snapshot file index.
class SourceCache {
public:
    SourceCache(const indexer::IndexSnapshot& snap, std::filesystem::path root)
        : snap_(snap), root_(std::move(root)) {}

    const render::SourceFile& get(std::uint32_t file);

    /// A definition's signature (one line, whitespace folded, ≤ 200 chars)
    /// from a fresh file; nullopt when the file drifted or has none.
    std::optional<std::string> signature(indexer::Row row);

private:
    const indexer::IndexSnapshot& snap_;
    std::filesystem::path root_;
    std::map<std::uint32_t, render::SourceFile> files_;
};

/// Paging: items [offset, offset + limit) and the `next` cursor when more remain.
struct Page {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::optional<std::string> next_cursor;
};

Page page(std::size_t total, std::size_t offset, std::size_t limit);

/// `{"a":"b",...}` from key/value pairs whose values are already JSON.
std::string json_args(const std::vector<std::pair<std::string, std::string>>& pairs);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_COMMON_HPP
