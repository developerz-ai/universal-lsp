// The plugin manifest schema — ONE table (schema.cpp) that drives both the load
// validation and the generated docs/plugins/schema.md, so the two cannot drift
// (engine_plugin_schema_doc_test fails when they do).
//
// plugin.lua's returned table is first copied out of Lua into a `Tree` (plain
// data; a Lua function becomes a numbered slot), then validated here, then read
// into native structs by manifest.cpp and compile_rules.cpp. Nothing downstream
// touches Lua.
#ifndef ULSP_ENGINE_PLUGIN_SCHEMA_HPP
#define ULSP_ENGINE_PLUGIN_SCHEMA_HPP

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ulsp::plugin {

struct Tree;

/// A Lua table: string keys (sorted) and/or the 1..n sequence part.
struct Table {
    std::vector<std::string> keys;
    std::vector<Tree> values; // parallel to `keys`
    std::vector<Tree> items;

    const Tree* find(std::string_view key) const noexcept;
};

/// A Lua function, by its index in the plugin's callback list.
struct FunctionSlot {
    std::uint32_t slot = 0;
};

struct Tree {
    std::variant<bool, std::int64_t, double, std::string, FunctionSlot, Table> value;
};

/// Where a callback sits in plugin.lua's table: keys from the root.
using PathKey = std::variant<std::string, std::int64_t>;

struct CallbackPath {
    std::vector<PathKey> keys;
    std::string display; // "imports.resolvers[2].fn"
};

enum class FieldType : std::uint8_t { string, integer, boolean, function, list, record, named_map };

/// One schema row. `path` is dotted from the root; `[]` stands for "each item"
/// ("languages[].extensions[]"), and `[*]` for each value of a named map.
struct FieldSpec {
    std::string_view path;
    FieldType type;
    bool required;
    std::string_view summary;
    std::span<const std::string_view> choices; // non-empty: the string must be one of these
};

/// Every row, parents before children.
std::span<const FieldSpec> schema();

/// A key a minor release may change or remove (docs/engine/stability.md), with
/// everything under it. Every other row is stable within a major version.
struct ProvisionalKey {
    std::string_view path;
    std::string_view why;
};

std::span<const ProvisionalKey> provisional_keys();

/// The provisional key `path` is or sits under; nullptr for a stable one.
const ProvisionalKey* provisional(std::string_view path);

/// The provisional keys the validated table `root` holds, in the schema's order.
std::vector<std::string_view> provisional_in(const Table& root);

/// A key that left the schema: what its refusal says instead of "unknown".
struct RemovedKey {
    std::string_view path;
    std::string_view why;
    std::string_view fix;
};

std::span<const RemovedKey> removed_keys();

/// Throws `PluginError` (seam `source`) at the first key that breaks the
/// schema: an unknown key, a wrong type, a value outside `choices`, a missing
/// required key. The message names the key as plugin.lua spells it.
void validate(const Tree& root, std::string_view source);

/// docs/plugins/schema.md, rendered from `schema()`.
std::string render_schema_markdown();

/// The one error shape for plugin.lua: "key '<key>' <problem>" plus the fix.
[[noreturn]] void fail_at(std::string_view source, std::string_view key, const std::string& problem,
                          const std::string& fix);

// Readers over an already-validated table: a type mismatch here is a bug in
// the schema table, so it throws `InvariantError`, never `PluginError`.
const Table* table_at(const Table& table, std::string_view key);
const std::string* string_at(const Table& table, std::string_view key);
std::optional<std::int64_t> integer_at(const Table& table, std::string_view key);
std::optional<FunctionSlot> function_at(const Table& table, std::string_view key);
/// A list of strings; empty when the key is absent.
std::vector<std::string> strings_at(const Table& table, std::string_view key);
/// A list of tables; empty when the key is absent.
std::vector<const Table*> tables_at(const Table& table, std::string_view key);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_SCHEMA_HPP
