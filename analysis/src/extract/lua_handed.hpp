// Lua, Luau: which table a file returns, and what the top of the file declares in no table that
// others reach through that one: `return { open = open }`, `Till.open = open`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_LUA_HANDED_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_LUA_HANDED_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Whether whoever requires the file whose tree has `root` gets what it ends with returning, if it
/// gets anything that has members: not the one of two, `if x then return Row end` and `return Kit`.
bool returns_one(TSNode root, std::string_view source);

/// Whether the variable `name` of the file whose tree has `root` is given one value alone, so that
/// what the file says of the name is said of what it returns: no `Kit = other` below `local Kit =
/// {}`.
bool returns_declared(TSNode root, std::string_view name, std::string_view source);

/// Sets modifier::handed on each function and value of `f`, whose text is `source` and whose tree
/// has `root`, that the file puts under its own name into the table that it returns. A global of a
/// Lua file whose environment that is (`_ENV = kit`, `module(...)`) is in it already. After
/// NamespaceAliases, which says what is returned.
void mark_handed(FileFacts& f, TSNode root, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_LUA_HANDED_HPP
