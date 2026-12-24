// Where C++ code reads as the declaration of a function and is none: a macro in a class, and
// what a class only makes its friend.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_MACRO_USE_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_MACRO_USE_HPP

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// `NO_COPY(Store);` in a class, `LIB_CHECK(int);` in a namespace: read as a function without
/// a return type. A constructor has the name of the class around it, and a deduction guide
/// (`Box(int) -> Box<int>;`) says what it gives.
bool cpp_macro_use(TSNode name, std::string_view source);

/// `friend int scale(const Dec& d);`: a function that is another scope's, declared there. No
/// ordinary lookup finds it by this (C++ [namespace.memdef]). One with a body is defined here.
bool cpp_befriended(TSNode name);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_MACRO_USE_HPP
