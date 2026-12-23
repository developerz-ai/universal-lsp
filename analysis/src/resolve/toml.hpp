// A TOML 1.0 reader for the build files resolution reads as data (Cargo.toml):
// tables, arrays of tables, dotted and quoted keys, inline tables, the four kinds
// of string. A number or a date is kept as it is written, nothing here reads one.
// Not a validating parser of either: a key set twice or text it cannot read is
// refused, never guessed at. engine/src/workspace/toml_lite is another thing: the
// strict subset ulsp.toml may use, out of this library's reach.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_TOML_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_TOML_HPP

#include "engine/core/error.hpp"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

struct TomlValue {
    enum class Kind : std::uint8_t { table, array, string, boolean, other };

    Kind kind = Kind::table;
    /// A string's value; a number's or a date's text.
    std::string text;
    bool truth = false;
    /// An array's elements, or a table's values in document order, beside their keys.
    std::vector<TomlValue> items;
    std::vector<std::string> keys;

    /// The value a table has at the path `keys`; null where it, or a table on the
    /// way, is not there.
    const TomlValue* at(std::initializer_list<std::string_view> path) const;
    /// The string there; empty when there is none.
    std::string_view string_at(std::initializer_list<std::string_view> path) const;
    /// The boolean there, or `otherwise`.
    bool bool_at(std::initializer_list<std::string_view> path, bool otherwise) const;
};

/// The document's root table; a ConfigError saying where it stopped otherwise.
core::Result<TomlValue> read_toml(std::string_view text);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_TOML_HPP
