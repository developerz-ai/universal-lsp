// C23's `auto it = get();`: a variable that has the type of its value.
//
// To the grammar `auto` is a storage class, as in `auto int n;`, and a type is still to come: it
// reads a type `it`, and `get()` as a function that is declared. So the parser is given a type
// for the `auto`, of as many letters: every byte keeps its offset (parse/prefix_macros.hpp).
#ifndef ULSP_ANALYSIS_PARSE_C_AUTO_HPP
#define ULSP_ANALYSIS_PARSE_C_AUTO_HPP

#include "analysis/parse/prefix_macros.hpp"

#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

/// Each `auto` in `source` that no type follows, ascending: a name and `=`, `;` or `,` do.
std::vector<MacroSpan> c_autos(std::string_view source);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_C_AUTO_HPP
