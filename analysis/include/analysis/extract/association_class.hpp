// The class that a framework reads out of the name of a member: Rails' `has_many :line_items` is of
// a `LineItem` (plugin.lua `associations`).
#ifndef ULSP_ANALYSIS_EXTRACT_ASSOCIATION_CLASS_HPP
#define ULSP_ANALYSIS_EXTRACT_ASSOCIATION_CLASS_HPP

#include "engine/plugin/compile_rules.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

/// `LineItem` of `line_item`, and of `line_items` where `many` says how a name of several reads
/// for one. Acronyms are as in any other word: `HtmlPart` of `html_part`.
std::string association_class(std::string_view member,
                              const std::vector<plugin::SingularEnding>* many);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_ASSOCIATION_CLASS_HPP
