// How many arguments a call passes and a function takes, in Java, Kotlin, C# and Scala: what
// tells the overloads of a name apart, wherever in a hierarchy they stand (extract/arity.hpp).
// Of Swift, what a function takes. C and C++ have their own (cpp_arity.hpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_ARGUMENT_COUNTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_ARGUMENT_COUNTS_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <optional>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// How many arguments a list of parameters can be given.
struct Takes {
    unsigned least = 0;
    /// None: any number.
    std::optional<unsigned> most;
};

/// A list of arguments, by the name each grammar has for one.
bool lists_arguments(std::string_view type);

/// The first child of that type, a token too; null when there is none.
TSNode child_of_type(TSNode node, std::string_view wanted);

/// The arguments in `list`; nullopt when one stands for any number, or cannot be read.
std::optional<unsigned> arguments_in(TSNode list);
/// What the parameters in `list` take; nullopt when that cannot be read.
std::optional<Takes> taken_by(TSNode list);

/// Whether `node` is `int x` of Java's `record Point(int x)`, which makes the field and `x()`.
bool record_component(TSNode node);

/// The rows of Arity for reference `ref`, the call named `name`, and definition `def` at
/// `function`; none where the syntax does not say. `on_first`: C#'s `M(this Store s)`, whose
/// first parameter is what stands before the dot in `s.M()`, and an argument in `Ext.M(s)`.
void add_call(Arity& arity, std::uint32_t ref, TSNode name);
void add_function(Arity& arity, std::uint32_t def, TSNode function, bool on_first);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_ARGUMENT_COUNTS_HPP
