// SHA-256 (FIPS 180-4) for the plugin store: the serving library checks a
// stored plugin against its pinned content hash before running its Lua, and
// links no TLS library to borrow one from (ADR 0016, ADR 0018). Not a
// general-purpose hash: "did these bytes change" is core/hash.hpp's XXH3.
#ifndef ULSP_ENGINE_PLUGIN_SHA256_HPP
#define ULSP_ENGINE_PLUGIN_SHA256_HPP

#include <string>
#include <string_view>

namespace ulsp::plugin {

/// Lowercase hex SHA-256 of `bytes`.
std::string sha256_hex(std::string_view bytes);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_SHA256_HPP
