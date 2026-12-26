// Go 1.26's `new(limit + 1)`: a pointer to a value, where `new(T)` is one to a zero T.
//
// The grammar reads a type between those parentheses, and an error in every other text. So the
// parser is given spaces for the `new` in front of a value, and reads the parentheses around an
// expression that are left (parse/prefix_macros.hpp).
#ifndef ULSP_ANALYSIS_PARSE_GO_NEW_HPP
#define ULSP_ANALYSIS_PARSE_GO_NEW_HPP

#include "analysis/parse/prefix_macros.hpp"

#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

/// Each `new` in `source` that is given what can be no type, ascending. `new(limit)` and
/// `new(limits[i])` can be either, and are left, as is the name of a method. None where the text
/// declares a function `new` itself.
std::vector<MacroSpan> go_new_of_values(std::string_view source);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_GO_NEW_HPP
