// `explore`'s focused half: for the symbols a query names exactly, where they
// are used (each call site's line, the way a grep shows it) and what they call
// — what an agent needs before an edit, at a fraction of the callers' bodies.
// No line here is shaped like a dz-parsed line (explore.cpp, ADR 0012): no
// `- \`name\` (path:line)` definition line, no `**\`path\`**` block header.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_SITES_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_SITES_HPP

#include "mcp/tools/common.hpp"

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

namespace ulsp::mcp::detail {

/// Decodes the facts of every file with a use of `rows`, on several threads: call_sites() lists
/// the uses from them, one file after the other. Called before the searches for who else has the
/// names, which come to most of these files too and would decode each for themselves. The deadline
/// does not stop it: call_sites() lists what edges say however late it is, and would decode the
/// rest on one thread. An answer past it took 0.35 s for a hub used in 8,000 files of 1,000 lines
/// with four threads, and 0.7 s with one.
void read_users(const ToolEnv& env, const std::vector<indexer::Row>& rows);

/// "**Uses of `name`** (N; M in tests)" and every place, up to files_shown files of a hub:
/// `- path:line in \`caller\`: \`code\`` where they are few, else `- path:3,17,40`, a file's
/// lines together; test sites always so. The last line says whether that is all, and what else
/// spells the name. One section per symbol of `rows` (a C/C++ function's declarations are one, and
/// so are the places of a container that several files open),
/// never per simple name: `Store.pool` and `tests.pool` are two. "" when nothing references
/// them. `room`: the characters the answer has for it, past which no code is shown (fit_uses
/// cuts what is longer still). `cut` is set when half of the time that is left was not
/// enough to read what the sites mean and who else writes the names: what edges say is listed all
/// the same, and the last line of a section says what was not read.
std::string call_sites(const ToolEnv& env, SourceCache& sources,
                       const std::vector<indexer::Row>& rows, std::size_t room,
                       std::atomic<bool>& cut);

/// One line for each name of `rows` that other definitions have too: how many, and where the
/// first are. They follow the uses: what was asked about comes first.
std::string namesakes(const indexer::IndexSnapshot& snap, const std::vector<indexer::Row>& rows);

/// "Calls `a` path:line, `b` path:line" for what `rows` call (certain edges),
/// one line per row that calls anything; "" when none do.
std::string callees(const indexer::IndexSnapshot& snap, const std::vector<indexer::Row>& rows);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_SITES_HPP
