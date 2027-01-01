// Reading the types of a method's parameters, `(int,Map<K,V>)` (extract::Defs::parameters).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_OVERRIDE_TYPES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_OVERRIDE_TYPES_HPP

#include <cstddef>
#include <string_view>

namespace ulsp::analysis::resolve {

/// Types of C#, Kotlin and Swift that no file defines.
bool built_in(std::string_view type);
/// Swift's `[Int]` and C#'s `int[]`, which no class is.
bool array_type(std::string_view type);
/// A character of a type's name.
bool type_word(char c);
/// The next of `int,Map<K,V>`, cut from `list`.
std::string_view take_type(std::string_view& list);
std::size_t count_types(std::string_view list);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_OVERRIDE_TYPES_HPP
