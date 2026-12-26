// Whether a table can be appended to a user's TOML file: which tables and keys the
// text already defines, however they are spelled, never what the values mean.
// Private to engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_TOML_SCAN_HPP
#define ULSP_ENGINE_SRC_INSTALL_TOML_SCAN_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::install::detail {

struct TomlPlace {
    enum class State : std::uint8_t {
        open,    // `[path]` at the end of the text defines a new table; the text may have ones
                 // below it, `[path.env]`, which stand before it as well as after
        defined, // the text has it: a header, dotted keys, or inside an inline table
        closed,  // a table above it is a value (`mcp_servers = { … }`), which no header extends
    };

    State state = State::open;
    std::size_t line = 0; // of what is in the way, from 1
};

/// A ConfigError naming the line when `text` cannot be read as TOML.
core::Result<TomlPlace> place_for_table(std::string_view text, std::span<const std::string> path);

} // namespace ulsp::install::detail

#endif // ULSP_ENGINE_SRC_INSTALL_TOML_SCAN_HPP
