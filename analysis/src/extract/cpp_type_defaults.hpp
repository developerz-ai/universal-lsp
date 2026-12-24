// `template <class V = N::T> struct Box`: a `Box<>` is a `Box<N::T>`, so a call that is given one
// looks in `N` too (C++ [basic.lookup.argdep]). Read by resolve/cpp_associated.cpp.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_TYPE_DEFAULTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_TYPE_DEFAULTS_HPP

#include "analysis/extract/file_facts.hpp"
#include "interner.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// The rows of `aliases` for the type parameters of the class template `declaration`, in `scope`.
void cpp_type_defaults(TSNode declaration, std::string_view source, Span scope, CppScope kind,
                       NamespaceAliases& aliases, Interner& intern);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_TYPE_DEFAULTS_HPP
