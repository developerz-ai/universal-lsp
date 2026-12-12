#include "imports.hpp"
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve::detail {

std::vector<SymRef> csharp_alias_declarations(Workspace& ws, const FileRecord& importer,
                                              std::uint32_t row, Sid name) {
    const auto& facts = importer.surface();
    const auto scope = importer.import_scopes[row];
    auto spec = facts.str(facts.imports.spec[row]);
    std::string_view qualifier;
    if (spec.starts_with("global::")) {
        spec.remove_prefix(8);
    } else if (scope != extract::kNone) {
        qualifier = facts.str(facts.defs.qualified_name[scope]);
    } else if (!facts.package.empty()) {
        const auto begin = facts.imports.range[row].bytes.begin;
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if (facts.defs.kind[d] == extract::DefKind::module &&
                facts.str(facts.defs.qualified_name[d]) == facts.package &&
                facts.defs.range[d].bytes.end <= begin) {
                qualifier = facts.package;
                break;
            }
        }
    }
    for (;;) {
        const auto candidate = qualifier.empty() ? std::string(spec)
                                                 : std::string(qualifier) + "." + std::string(spec);
        std::vector<SymRef> found;
        for (const auto& entry : ws.names.by_name(name)) {
            if (entry.family == importer.family && entry.global &&
                accepts(extract::RefContext::type, entry.kind) &&
                ws.records[entry.ref.file].declares_import(candidate, entry.ref.def)) {
                found.push_back(entry.ref);
            }
        }
        if (!found.empty() || qualifier.empty()) {
            return found;
        }
        const auto parent = qualifier.rfind('.');
        qualifier =
            parent == std::string_view::npos ? std::string_view{} : qualifier.substr(0, parent);
    }
}

ImportResolution resolve_csharp_alias(Workspace& ws, const FileRecord& importer,
                                      std::uint32_t row) {
    ImportResolution out;
    const auto spec = importer.surface().str(importer.surface().imports.spec[row]);
    const auto last = spec.find_last_of(".:");
    out.original = last == std::string_view::npos ? spec : spec.substr(last + 1);
    out.declaring_only = true;
    const auto name = ws.strings.intern(out.original);
    for (const auto ref : csharp_alias_declarations(ws, importer, row, name)) {
        if (std::ranges::find(out.targets, ref.file) == out.targets.end()) {
            out.targets.push_back(ref.file);
        }
    }
    out.external = out.targets.empty();
    return out;
}

} // namespace ulsp::analysis::resolve::detail
