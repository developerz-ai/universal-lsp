// Python's class-body scoping, shared by the lookups that read it.
#ifndef ULSP_ANALYSIS_RESOLVE_PYTHON_SCOPES_HPP
#define ULSP_ANALYSIS_RESOLVE_PYTHON_SCOPES_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::resolve {

/// Python: a class body is a scope to its own statements alone, and a function or a
/// class nested in it skips it. Whether the first definition around `enclosing` that
/// `holds` is a class reached through such a nested one.
template <class Holds>
bool python_class_skipped(const extract::Defs& defs, std::uint32_t enclosing, const Holds& holds) {
    bool nested = false;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        const auto kind = defs.kind[p];
        if (holds(p)) {
            return nested && kind == extract::DefKind::class_;
        }
        nested = nested || kind == extract::DefKind::function || kind == extract::DefKind::method ||
                 kind == extract::DefKind::class_;
    }
    return false;
}

/// Python: a definition in a class body, which a bare name reaches only from that body
/// (Lookup::local and Lookup::nested), never as a name of the workspace (Lookup::unseen).
inline bool python_class_attribute(std::string_view language, const extract::Defs& defs,
                                   std::uint32_t def) {
    return language == "python" && defs.parent[def] != extract::kNone;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_PYTHON_SCOPES_HPP
