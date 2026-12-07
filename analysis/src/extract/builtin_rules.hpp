// Built-in extraction rules, one builder per language, until the Lua plugin
// layer supplies them. Split by family only to keep files short.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_BUILTIN_RULES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_BUILTIN_RULES_HPP

#include "analysis/extract/rules.hpp"

namespace ulsp::analysis::extract::detail {

ExtractionRules c_rules();
ExtractionRules cpp_rules();
ExtractionRules go_rules();
ExtractionRules java_rules();
ExtractionRules rust_rules();

ExtractionRules javascript_rules();
ExtractionRules typescript_rules();
ExtractionRules python_rules();
ExtractionRules ruby_rules();
ExtractionRules lua_rules();
ExtractionRules markdown_rules();

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_BUILTIN_RULES_HPP
