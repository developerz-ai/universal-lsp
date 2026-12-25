// What a JavaScript, TypeScript or Lua file hands out as its module, as its tree has it:
// `module.exports = { .. }`, `export default api`, `return M`, and the variable that holds it.
// Each `lua` below: the tree is Lua's.
#ifndef ULSP_ENGINE_SRC_INDEX_MODULE_OBJECTS_HPP
#define ULSP_ENGINE_SRC_INDEX_MODULE_OBJECTS_HPP

#include <tree_sitter/api.h>

#include <optional>
#include <string_view>

namespace ulsp::indexer::syntax {

/// The module itself, and what an import takes that names nothing in it.
inline constexpr std::string_view whole_module = "default";

TSNode field(TSNode node, std::string_view name);
bool has_token(TSNode node, std::string_view token);
std::string_view unquoted(std::string_view text);

/// What an assignment to `left` hands out: `exports.open` is `open`, `module.exports` the
/// module. Nothing for a place that is no export. Any table of a Lua file may be the one
/// it returns.
std::optional<std::string_view> handed_out(std::string_view left, bool lua);

/// Whether `place` is what the file hands out: `exports`, `module.exports`, or a variable that
/// holds it. `root` is the file's.
bool is_module(TSNode place, TSNode root, std::string_view text, bool lua);

/// Whether the object or table `value` is what the file hands out: `module.exports = { .. }`,
/// `export default { .. }`, `return { .. }`, `Object.assign(exports, { .. })`, or by a variable.
bool becomes_module(TSNode value, TSNode root, std::string_view text, bool lua);

/// `api` of `const api = { .. }` and of Lua's `local api = { .. }`, for the object `value`; ""
/// where no one variable holds it.
std::string_view holder_of(TSNode value, std::string_view text, bool lua);

} // namespace ulsp::indexer::syntax

#endif // ULSP_ENGINE_SRC_INDEX_MODULE_OBJECTS_HPP
