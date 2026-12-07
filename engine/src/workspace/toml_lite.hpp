// A strict TOML subset for `ulsp.toml` — exactly what docs/engine/config.md
// uses, nothing more: `[table]` / `[a.b]` headers, `key = value` with bare or
// "quoted" keys, and values that are strings ("basic" or 'literal'), arrays of
// strings (may span lines, trailing comma allowed), booleans and decimal
// integers. Everything else TOML allows — floats, dates, inline tables, arrays
// of tables, dotted keys, multi-line strings — is a `ConfigError` naming the
// line, never a silent skip.
#ifndef ULSP_ENGINE_WORKSPACE_TOML_LITE_HPP
#define ULSP_ENGINE_WORKSPACE_TOML_LITE_HPP

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace ulsp::workspace::toml {

using Value = std::variant<bool, std::int64_t, std::string, std::vector<std::string>>;

struct Entry {
    Value value;
    unsigned line = 0;
};

struct Table {
    unsigned line = 0; // of the header; 0 for the root table
    /// In file order: order is meaning for pattern lists (last match wins).
    std::vector<std::pair<std::string, Entry>> entries;

    const Entry* find(std::string_view key) const noexcept {
        for (const auto& [name, entry] : entries) {
            if (name == key) {
                return &entry;
            }
        }
        return nullptr;
    }
};

/// Tables by dotted name; the root table is "" and always present.
using Document = std::map<std::string, Table, std::less<>>;

/// `source` names the text in errors ("ulsp.toml"). Throws `ConfigError`
/// naming `source:line` and the offending key on anything outside the subset,
/// a duplicate key, or a duplicate table.
Document parse(std::string_view text, std::string_view source);

/// "string", "array of strings", "boolean", "integer" — for type errors.
std::string_view type_name(const Value& value) noexcept;

} // namespace ulsp::workspace::toml

#endif // ULSP_ENGINE_WORKSPACE_TOML_LITE_HPP
