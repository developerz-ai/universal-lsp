// What the parts of compile_rules() share.
#ifndef ULSP_ENGINE_SRC_PLUGIN_COMPILE_PARTS_HPP
#define ULSP_ENGINE_SRC_PLUGIN_COMPILE_PARTS_HPP

#include "engine/plugin/compile_rules.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::plugin {

/// `types.nodes[3]`: how an error names item `index` of `list`.
std::string item_key(std::string_view list, std::size_t index);

/// A 1-based argument index, defaulted when absent.
std::uint32_t argument_index(const Table& table, std::string_view field, std::uint32_t fallback,
                             std::string_view source, const std::string& key);

/// The `types` table (compile_type_rules.cpp).
TypeRuleTables types(const Table& table, std::string_view source);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_SRC_PLUGIN_COMPILE_PARTS_HPP
