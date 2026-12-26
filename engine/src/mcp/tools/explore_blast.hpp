// `explore`'s first section, "Blast radius": a line for each symbol the query is
// about, who calls it and which tests reach it. dz parses these lines (explore.cpp,
// ADR 0012).
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_BLAST_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_BLAST_HPP

#include "mcp/tools/common.hpp"

#include <string>
#include <vector>

namespace ulsp::mcp::detail {

/// The heading, then for each symbol of `rows` (symbols_of), the first eight,
/// ``- `Name` (path:LINE) — N callers in `a`, `b` +K more; tests: `t`  #handle``.
/// With no caller, `0 callers proven, unexplained: …` (render/uses.hpp). A type has who names it
/// after who makes one, `1 caller in `a`, 2 references in `b``, or alone, `2 references in `b``;
/// with neither, `0 references proven, unexplained: …`. With no proven test,
/// `tests: none proven, N possible: …` or `tests unknown` (index/test_evidence.hpp). `cut` is set
/// when the deadline stopped the search for the tests of one, whose line then says so.
std::string blast_radius(const ToolEnv& env, const std::vector<indexer::Row>& rows, bool& cut);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_BLAST_HPP
