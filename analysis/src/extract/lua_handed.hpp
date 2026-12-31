// Lua, Luau: what the top of a file declares in no table, and which of it others reach through the
// table that `require` gives them: `{ open = open }`, `Till.open = open`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_LUA_HANDED_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_LUA_HANDED_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Sets modifier::handed on each function and value of `f`, whose text is `source` and whose tree
/// has `root`, that the file puts into a table under its own name. A global of a Lua file that sets
/// its environment (`_ENV = kit`, `module(...)`) is in that table already.
void mark_handed(FileFacts& f, TSNode root, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_LUA_HANDED_HPP
