// `explore`'s first section, "Blast radius": a line for each symbol the query is
// about, who calls it and which tests reach it. dz parses these lines (explore.cpp,
// ADR 0012).
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_BLAST_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_BLAST_HPP

#include "mcp/tools/common.hpp"

#include <atomic>
#include <string>
#include <vector>

namespace ulsp::mcp::detail {

/// The heading, then for each symbol of `rows` (symbols_of), the first eight,
/// ``- `Name` (path:LINE) — N callers in `a`, `b` +K more; tests: `t`  #handle``.
/// With no caller, `0 callers proven, unexplained: …` (render/uses.hpp). A type has who names it
/// after who makes one, `1 caller in `a`, 2 references in `b``, or alone, `2 references in `b``;
/// with neither, `0 references proven, unexplained: …`. With no proven test,
/// `tests: none proven, N possible: …` or `tests unknown` (index/test_evidence.hpp). `cut` is set
/// when half of the time that is left was not enough for the uses and the tests of them all: the
/// line of each says what was not looked at.
std::string blast_radius(const ToolEnv& env, const std::vector<indexer::Row>& rows,
                         std::atomic<bool>& cut);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_BLAST_HPP
