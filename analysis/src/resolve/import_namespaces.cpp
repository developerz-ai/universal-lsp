// The namespace an import is written in, and one it puts in scope in a whole project.
#include "qualified_names.hpp"

namespace ulsp::analysis::resolve {

std::vector<std::uint32_t> import_namespaces(const extract::FileFacts& facts) {
    // Both tables are in document order, and a namespace's range holds its own.
    std::vector<std::uint32_t> out(facts.imports.size(), extract::kNone);
    std::vector<std::uint32_t> open;
    std::uint32_t next = 0;
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        const auto at = facts.imports.range[i].bytes.begin;
        for (; next < facts.defs.size() && facts.defs.range[next].bytes.begin <= at; ++next) {
            if (facts.defs.kind[next] == extract::DefKind::module) {
                open.push_back(next);
            }
        }
        while (!open.empty() && facts.defs.range[open.back()].bytes.end <= at) {
            open.pop_back();
        }
        out[i] = open.empty() ? extract::kNone : open.back();
    }
    return out;
}

std::string_view project_namespace(const extract::FileFacts& facts, std::uint32_t row) {
    // `global using E = Ext;` binds the name E: it brings no extension into scope.
    if (facts.imports.project_wide[row] == 0 || facts.imports.bound_count[row] != 0) {
        return {};
    }
    auto spec = facts.str(facts.imports.spec[row]);
    return spec.starts_with("global::") ? spec.substr(8) : spec;
}

} // namespace ulsp::analysis::resolve
