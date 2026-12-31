// One C/C++ function or variable, declared any number of times and defined once. Its rows
// are one entity when they share the qualified name, the linkage and the
// parameter types, and exactly one is a definition. Types spelled another way are the same
// where nothing else is left for either (Members::join_spellings), and `void f();` of C, which
// does not say them, has those of the definition (Members::join_open). A second definition is
// another program's, or another function's: then only what one file both declares and
// defines is proven.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_ENTITIES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_ENTITIES_HPP

#include "lookup.hpp"

#include <vector>

namespace ulsp::analysis::resolve {

/// Leaves one target for each entity: what `root` itself holds, else a
/// declaration, else the definition; of a class always the definition.
void merge_cpp_entities(Workspace& ws, FileId root, std::vector<SymRef>& targets);

/// Whether they are a declaration and the definition of one function, or two declarations of it.
bool cpp_one_function(Workspace& ws, SymRef a, SymRef b);

/// What `class X;` may be the declaration of, when no one definition is it alone: each
/// `class X {` of that name. Empty for anything else.
std::vector<SymRef> cpp_written_out(Workspace& ws, SymRef declared);

/// `defines` edges from the functions and classes `file` defines to their declarations.
void cpp_definition_edges(Workspace& ws, FileId file, FlatSet<Sid>& consulted,
                          std::vector<ResolvedEdge>& out);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_ENTITIES_HPP
