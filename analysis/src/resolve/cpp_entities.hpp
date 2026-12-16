// One C/C++ function, declared any number of times and defined once. Its rows
// are one entity when they share the qualified name, the linkage and the
// parameter types, and at most one is a definition. A second definition is
// another program's, or another function's: then nothing is proven.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_ENTITIES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_ENTITIES_HPP

#include "lookup.hpp"

#include <vector>

namespace ulsp::analysis::resolve {

/// Leaves one target for each entity: what `root` itself holds, else a
/// declaration, else the definition.
void merge_cpp_entities(const Workspace& ws, FileId root, std::vector<SymRef>& targets);

/// `defines` edges from the functions `file` defines to their declarations.
void cpp_definition_edges(const Workspace& ws, FileId file, FlatSet<Sid>& consulted,
                          std::vector<ResolvedEdge>& out);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_ENTITIES_HPP
