#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP

#include "lookup.hpp"

#include <algorithm>
#include <span>

namespace ulsp::analysis::resolve {

inline Outcome cpp_namespace_lookup(const FileRecord& file, const extract::FileFacts& facts,
                                    FileId id, Sid name, Sid name_space, std::uint32_t ref) {
    const auto& defs = facts.defs;
    const auto entries = file.by_name.find(name);
    const auto namespaces = file.by_name.find(name_space);
    // The extractor certified the source surface. Any competing same-file
    // spelling, even in another scope, prevents promotion in this subset.
    if (entries.size() != 1 || namespaces.size() != 1) {
        return {};
    }
    const auto target = entries.front();
    const auto owner = namespaces.front();
    if (defs.kind[target] != extract::DefKind::class_ || defs.parent[target] != owner ||
        defs.kind[owner] != extract::DefKind::module || defs.parent[owner] != extract::kNone ||
        defs.name_range[owner].bytes.end > facts.namespace_directives.statement.front().begin ||
        defs.name_range[target].bytes.end > facts.refs.range[ref].bytes.begin) {
        return {};
    }
    return Outcome::of({{id, target}}, graph::Provenance::resolved);
}

/// A translation-unit-scope `using namespace X;` makes the names of X visible
/// to the refs that follow it. An include carries X's definitions into the
/// translation unit, but the include's export table holds only top-level defs,
/// so a namespaced class is not findable through it. Promote only when the
/// directive precedes the ref and exactly one class of X exists across the
/// included headers. Anything less (no class, a competing spelling) stays
/// conservative.
///
/// `files` is the referencing file's wildcard-import closure. `facts` and
/// `record` describe the referencing file, `id` is its FileId.
Outcome cpp_included_namespace_lookup(const Workspace& ws, const FileRecord& record,
                                      const extract::FileFacts& facts, FileId id, Sid name,
                                      std::uint32_t ref, std::span<const FileId> files);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
