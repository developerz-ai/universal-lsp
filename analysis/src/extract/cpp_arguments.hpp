// The types of a C++ call's arguments, whose namespaces an unqualified name is
// looked up in too (argument-dependent lookup).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_ARGUMENTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_ARGUMENTS_HPP

#include "cpp_locals.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Adds those of the `call_expression` `call` to `locals`, when its callee is a bare name.
void cpp_call_arguments(TSNode call, std::string_view source, CppLocals& locals);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_ARGUMENTS_HPP
