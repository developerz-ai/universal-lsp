// Where C++ code reads as the declaration of a function and is none: a macro in a class, with
// a `;` or without, what a class only makes its friend, and an object made in a body.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_MACRO_USE_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_MACRO_USE_HPP

#include "analysis/parse/prefix_macros.hpp"
#include "cpp_macro_bodies.hpp"

#include <tree_sitter/api.h>

#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// `NO_COPY(Store);` in a class, `LIB_CHECK(int);` in a namespace: read as a function without
/// a return type. A constructor has the name of the class around it, and a deduction guide
/// (`Box(int) -> Box<int>;`) says what it gives.
bool cpp_macro_use(TSNode name, std::string_view source);

/// `friend int scale(const Dec& d);`: a function that is another scope's, declared there. No
/// ordinary lookup finds it by this (C++ [namespace.memdef]). One with a body is defined here.
bool cpp_befriended(TSNode name);

/// `Lock lock(mutex);`, `Row row(make(id), rows[0]);` in a body: an object made of values, each
/// of which reads as a parameter without a name. Where one of them is a type the language has a
/// function there; nobody declares one in a body so.
bool cpp_object(TSNode name);

/// What `macro` uses, `Q_PROPERTY(Row row READ row)`, which the parser was not shown: the
/// macro, the type it is given first, and each name behind a word in capitals. What the others
/// are, the macro decides: nothing is said of them. `GUARDED_BY(mu)` is given values: each name
/// in it but a member's.
std::vector<MacroUse> cpp_called(std::string_view source, parse::MacroSpan macro);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_MACRO_USE_HPP
