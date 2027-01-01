// C#, Kotlin: how many types a call writes, `Get<Row>(1)`, and how many a function declares. A call
// writes all of them or none, so a method that declares another number is not what it means.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_TYPE_COUNTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_TYPE_COUNTS_HPP

#include "analysis/extract/arity.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Refs::mixin of the call named `name`: kTypesWritten and how many; 0 where it writes none.
std::uint8_t types_written(TSNode name);

/// Arity::shape of the last function of `arity`, which is `function` in a language that
/// counts_types().
void add_types(Arity& arity, TSNode function, std::string_view language, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_TYPE_COUNTS_HPP
