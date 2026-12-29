// What stands before a name of Java or Kotlin, where the text alone would mislead.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_JVM_RECEIVER_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_JVM_RECEIVER_HPP

#include "lexical_hints.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Kotlin's `::helper`: named with nothing before it, a function is what a call of it here is.
bool bare_reference(TSNode name);

/// Whether `name` stands behind `::`: `this::size`, `Till::size`, Kotlin's `::size`.
bool behind_colons(std::string_view source, TSNode name);

/// receiver_before(): `@p1.Mark` is of the package `p1`, and `x::grow` a member of the value `x`,
/// as Java's `make()::grow` and `System.out::println` are of one, where `Store::grow` is of the
/// class.
Receiver jvm_receiver_before(std::string_view source, TSNode of, MemberSyntax syntax, bool kotlin);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_JVM_RECEIVER_HPP
