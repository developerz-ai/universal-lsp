// Where a symbol is referenced, to the byte: the graph says which definition
// (or file top level) references it; the referencing file's facts say where.
// What `rename` (MCP and LSP), `references` and code lenses read, so they can
// never disagree on what "a reference" is.
#ifndef ULSP_ENGINE_INDEX_REFERENCE_SITES_HPP
#define ULSP_ENGINE_INDEX_REFERENCE_SITES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct ReferenceSite {
    std::uint32_t file = 0; // index into IndexSnapshot::files()
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    /// The resolver proved this site means the symbol. False: a candidate or
    /// heuristic edge, or a source that also reaches another same-name symbol.
    bool certain = true;
    std::uint32_t source = 0; // the referencing dense node
    std::uint32_t line = 0;   // 0-based, of `begin`
    /// The name in an import statement, not a use.
    bool import = false;
    bool keyword = false;
};

/// Edges a change propagates along (not structure, not history).
bool is_dependency(analysis::graph::EdgeKind kind) noexcept;

/// The unique indexed call target of a keyword argument's syntactic owner.
analysis::index::Row keyword_callee(const IndexSnapshot& snap, std::uint32_t source,
                                    const analysis::extract::FileFacts& facts, std::uint32_t call);

/// Python's indexed function-local variables currently represent parameters.
bool is_python_parameter(const analysis::extract::FileFacts& facts, std::uint32_t def);
bool is_python_parameter(const IndexSnapshot& snap, analysis::index::Row row);

/// References named `name` inside `source` (a definition, or a file's top level).
void sites_in_source(const IndexSnapshot& snap, std::uint32_t source, std::string_view name,
                     bool certain, std::vector<ReferenceSite>& out,
                     analysis::index::Row target = kNoIndex);

/// Every reference site of dense node `node` (its definition excluded),
/// sorted by file then offset, one per offset.
std::vector<ReferenceSite> reference_sites(const IndexSnapshot& snap, std::uint32_t node);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_REFERENCE_SITES_HPP
