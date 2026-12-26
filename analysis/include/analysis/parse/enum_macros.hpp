// Apple's macros for an enum: `typedef NS_ENUM(NSInteger, State) { StateOn, StateOff };`,
// in Objective-C and in the headers it shares with C and C++.
//
// The grammars read the macro as a type and the body as an error, and its values as more
// names of that type. So the parser is given `enum State { StateOn, StateOff };`, with
// spaces for the rest: every byte keeps its offset (parse/prefix_macros.hpp).
#ifndef ULSP_ANALYSIS_PARSE_ENUM_MACROS_HPP
#define ULSP_ANALYSIS_PARSE_ENUM_MACROS_HPP

#include "analysis/parse/prefix_macros.hpp"

#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

/// What of them the parser is not shown in `source`, ascending: the macro and its
/// arguments but for the name, and the macros behind a value or the body
/// (`StateOff NS_SWIFT_NAME(off) = 2`, `} API_AVAILABLE(ios(11.0));`).
std::vector<MacroSpan> enum_macros(std::string_view source);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_ENUM_MACROS_HPP
