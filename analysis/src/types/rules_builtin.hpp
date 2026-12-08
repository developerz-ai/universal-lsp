// Built-in type rules for languages whose plugin has not landed yet. The same
// struct a plugin's `types` table compiles to: moving one into its plugin.lua
// changes where the rows live, not what they say.
#ifndef ULSP_ANALYSIS_SRC_TYPES_RULES_BUILTIN_HPP
#define ULSP_ANALYSIS_SRC_TYPES_RULES_BUILTIN_HPP

#include "analysis/types/rules.hpp"

namespace ulsp::analysis::types {

/// tree-sitter-typescript (and its tsx dialect).
TypeRules typescript_rules();

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_SRC_TYPES_RULES_BUILTIN_HPP
