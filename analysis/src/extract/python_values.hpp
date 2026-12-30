// What the statements of a Python module say of its names, beside the definitions
// (extract::says_of_a_module). One walk over what runs when the module is read, and not a query: a
// pattern is held against each node of the file, and nearly all of those are in functions, which
// say something of the module's names only by `global`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_PYTHON_VALUES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_PYTHON_VALUES_HPP

#include "analysis/extract/vocabulary.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// `name` is `label`: kGivenValue, or kGivenLater in a function that says `global` of it, where a
/// value is given by what is no definition: under a condition, to one of several, by a loop, a
/// `with` or an `except`. `= None` gives nothing that can be called or has members. kOnlyTyped for
/// `limit: int`. kListedName for a string in `__all__`, which is kGivenValue itself where that is
/// more than one plain list of names.
///
/// Also each arm of an `if` or a `try` (python_arms.hpp): `name` is its statements, and `text` what
/// is said of them in the place of their own.
struct PythonValue {
    std::string_view label;
    TSNode name;
    std::string_view text{};
};

/// The label of the name in `from __future__ import annotations`, for in_annotation(). No fact.
inline constexpr std::string_view kPostponed = "postponed";

/// Of the tree of a Python file and its text. The thread needs a parse::ParentCache.
std::vector<PythonValue> python_values(TSNode root, std::string_view source);

/// Refs::mixin of `name`, by `context` a type or a value read: extract::kReadThere, or kReadLate,
/// in an annotation, else 0. `postponed`: the file has the import.
std::uint8_t in_annotation(std::string_view source, TSNode name, RefContext context,
                           bool postponed);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_PYTHON_VALUES_HPP
