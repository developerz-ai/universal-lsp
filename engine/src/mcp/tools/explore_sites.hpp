// `explore`'s focused half: for the symbols a query names exactly, where they
// are used (each call site's line, the way a grep shows it) and what they call
// — what an agent needs before an edit, at a fraction of the callers' bodies.
// No line here is shaped like a dz-parsed line (explore.cpp, ADR 0012): no
// `- \`name\` (path:line)` definition line, no `**\`path\`**` block header.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_SITES_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_SITES_HPP

#include "mcp/tools/common.hpp"

#include <string>
#include <vector>

namespace ulsp::mcp::detail {

/// "**Uses of `name`** (N; M in tests)" and one line per site:
/// `- path:line in \`caller\`: \`code\``, test sites folded per file. One
/// section per symbol of `rows` (a C/C++ function's declarations are one), never
/// per simple name: `Store.pool` and `tests.pool` are two. "" when nothing
/// references them. `cut` is set when the deadline left some of `rows` out.
std::string call_sites(const ToolEnv& env, SourceCache& sources,
                       const std::vector<indexer::Row>& rows, bool& cut);

/// "Calls `a` path:line, `b` path:line" for what `rows` call (certain edges),
/// one line per row that calls anything; "" when none do.
std::string callees(const indexer::IndexSnapshot& snap, const std::vector<indexer::Row>& rows);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_SITES_HPP
