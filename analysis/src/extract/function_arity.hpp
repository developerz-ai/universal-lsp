// Elixir and Erlang: a function is its name and how many arguments it takes, so `join/1` and
// `join/2` are two. How many each takes, and how many each call passes.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_FUNCTION_ARITY_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_FUNCTION_ARITY_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// `1-2` of `def area(shape, by \\ 1) when by > 0`, `1-1` of `@callback area(t()) :: float()`
/// and of Erlang's `area(Shape) -> 1.` (FileFacts::arguments_of). Empty: not told, or a
/// definition of another language.
std::string function_takes(std::string_view language, DefKind kind, TSNode node,
                           std::string_view source);

/// Refs::passed of a call by `name`, as Refs::mixin holds it: 0 where the syntax does not settle
/// it (`f(unquote_splicing(all))`). Of C# and Kotlin types_written(); 0 in the other languages.
std::uint8_t arguments_passed(std::string_view language, TSNode name, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_FUNCTION_ARITY_HPP
