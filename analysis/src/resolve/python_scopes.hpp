// Python's class-body scoping, shared by the lookups that read it.
#ifndef ULSP_ANALYSIS_RESOLVE_PYTHON_SCOPES_HPP
#define ULSP_ANALYSIS_RESOLVE_PYTHON_SCOPES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::resolve {

/// Whether the code at `at` in `enclosing` stands in the body of a class and does not see its
/// names, in a `lambda` or a comprehension (extract::kPastClass).
bool python_past_class(Workspace& ws, const FileRecord& r, std::uint32_t at,
                       std::uint32_t enclosing);

/// The scope in which the head of `def` is read, its defaults, annotations or bases: the class
/// whose body it stands in. Elsewhere `def`, which binds no name that is asked for there.
inline std::uint32_t python_head_scope(const extract::Defs& defs, std::uint32_t def) {
    const auto around = def == extract::kNone ? def : defs.parent[def];
    return around != extract::kNone && extract::names_type(defs.kind[around]) ? around : def;
}

/// Python: a class body is a scope to its own statements alone, and a function or a
/// class nested in it skips it. Whether the first definition around `enclosing` that
/// `holds` is a class reached through such a nested one. `past`: python_past_class().
template <class Holds>
bool python_class_skipped(const extract::Defs& defs, std::uint32_t enclosing, bool past,
                          const Holds& holds) {
    bool nested = past;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        const auto kind = defs.kind[p];
        if (holds(p)) {
            return nested && extract::names_type(kind);
        }
        nested = nested || extract::callable(kind) || extract::names_type(kind);
    }
    return false;
}

/// Whether `def`, an attribute of a class, is not there yet for a statement of the class at `at`:
/// `size = size`, `first = size` above it. Python reads what the module has then. An annotation may
/// be read later.
bool python_unbound_yet(const FileRecord& r, std::uint32_t def, std::uint32_t at,
                        extract::RefContext context);

/// Python: a definition in a class body, which a bare name reaches only from that body
/// (Lookup::local and Lookup::nested), never as a name of the workspace (Lookup::unseen).
inline bool python_class_attribute(std::string_view language, const extract::Defs& defs,
                                   std::uint32_t def) {
    return language == "python" && defs.parent[def] != extract::kNone;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_PYTHON_SCOPES_HPP
