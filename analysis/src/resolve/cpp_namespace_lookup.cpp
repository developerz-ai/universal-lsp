#include "cpp_namespace_lookup.hpp"

namespace ulsp::analysis::resolve {

Outcome cpp_included_namespace_lookup(const Workspace& ws, const FileRecord& record,
                                      const extract::FileFacts& facts, FileId id, Sid name,
                                      std::uint32_t ref, std::span<const FileId> files) {
    const auto& directives = facts.namespace_directives;
    if (directives.size() != 1 || files.empty() || ref == extract::kNone ||
        !record.by_name.find(name).empty()) {
        return {};
    }
    const auto directive = directives.statement.front();
    const auto scope = directives.scope.front();
    const auto at = facts.refs.range[ref].bytes;
    if (directive.end > at.begin || at.begin < scope.begin || at.end > scope.end) {
        return {};
    }
    // The directive must be at translation-unit scope: an anonymous or nested
    // namespace's scope span is a namespace_definition, not the whole file.
    // A top-level function or type has parent == kNone; a ref inside a
    // namespace or nested class has a def parent and stays on the local path.
    const auto enclosing = facts.refs.enclosing[ref];
    if (enclosing != extract::kNone && facts.defs.parent[enclosing] != extract::kNone) {
        return {};
    }
    const auto namespace_name = directives.name.front();
    std::vector<SymRef> found;
    for (const FileId file : files) {
        if (file == id) {
            continue;
        }
        const auto& header = ws.records[file];
        if (!header.header || header.language != record.language) {
            continue;
        }
        const auto& defs = header.surface().defs;
        for (const auto def : header.by_name.find(name)) {
            const auto owner = defs.parent[def];
            if (defs.kind[def] != extract::DefKind::class_ || owner == extract::kNone ||
                defs.kind[owner] != extract::DefKind::module ||
                defs.parent[owner] != extract::kNone ||
                header.surface().str(defs.name[owner]) != facts.str(namespace_name) ||
                !accepts(facts.refs.context[ref], defs.kind[def])) {
                continue;
            }
            found.push_back({file, def});
        }
    }
    // A second class of the same namespace elsewhere in the include closure
    // competes; a same-file spelling was rejected above.
    if (found.size() != 1) {
        return {};
    }
    return Outcome::of(std::move(found), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
