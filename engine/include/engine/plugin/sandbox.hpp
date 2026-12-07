// What a plugin's Lua can reach. Opened: base, string, table, math, utf8, and
// `os.clock` alone. Absent: io, the rest of os, package/require (and so
// package.loadlib), debug, coroutine, dofile, loadfile, print (stdout is the LSP
// wire), collectgarbage, string.dump.
//
// Replaced, because the instruction hook cannot see inside a C function:
//   - `load` compiles text only, at most 1 MiB, into a fresh environment;
//   - `setmetatable` refuses `__gc` (finalizers run with hooks off);
//   - string.find/match/gmatch/gsub refuse a pattern whose worst-case
//     backtracking cost, (len+1)^(quantifiers+1), exceeds 10^8;
//   - string.rep of nothing returns "" instead of looping n times;
//   - table.move refuses ranges over 2^24 elements.
// Every plugin runs in its own environment: shallow copies of the library
// tables, so one plugin cannot patch another's `string`.
#ifndef ULSP_ENGINE_PLUGIN_SANDBOX_HPP
#define ULSP_ENGINE_PLUGIN_SANDBOX_HPP

struct lua_State;

namespace ulsp::plugin {

/// Opens the sandboxed library into the state's globals. Raises Lua errors:
/// call only inside `lua_pcall` on a fresh state.
void open_sandbox(lua_State* state);

/// Pushes a fresh plugin environment built from the sandboxed globals. Raises
/// Lua errors: call only inside `lua_pcall`.
void push_sandbox_env(lua_State* state);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_SANDBOX_HPP
