#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP

#include "lookup.hpp"

#include <algorithm>
#include <optional>
#include <string_view>

namespace ulsp::analysis::resolve {

/// Resolve a name through a namespace alias (e.g., namespace fs = std::filesystem; fs::f()).
inline Outcome cpp_namespace_alias_lookup(const FileRecord& file, const extract::FileFacts& facts,
                                          FileId id, Sid name, Sid name_space,
                                          std::uint32_t /*ref*/) {
    const auto& defs = facts.defs;
    // Find the alias definition
    const auto aliases = file.by_name.find(name_space);
    for (const auto alias_row : aliases) {
        if (defs.kind[alias_row] == extract::DefKind::module &&
            defs.parent[alias_row] == extract::kNone) {
            // This is a namespace alias declaration - check its target
            for (std::size_t i = 0; i < file.namespace_alias_name.size(); ++i) {
                if (file.namespace_alias_name[i] == name_space) {
                    // Found the alias, now resolve the target namespace
                    Sid target_ns = file.namespace_alias_target[i];
                    // Look for the name in the target namespace
                    const auto target_rows = file.by_name.find(target_ns);
                    for (const auto target_row : target_rows) {
                        if (defs.kind[target_row] == extract::DefKind::module &&
                            defs.parent[target_row] == extract::kNone) {
                            const auto entries = file.by_name.find(name);
                            for (const auto entry : entries) {
                                if (defs.parent[entry] == target_row) {
                                    std::vector<SymRef> t;
                                    SymRef s;
                                    s.file = id;
                                    s.def = entry;
                                    t.push_back(s);
                                    return Outcome::of(std::move(t), graph::Provenance::resolved);
                                }
                            }
                        }
                    }
                    // Look for the name in the target namespace
                    // name is a Sid (string id from the pool), look it up directly
                    Sid name_ref = name; // Sid is uint32_t, already an interned string id
                    const auto target_entries = file.by_name.find(name_ref);
                    // Check if the target namespace contains the name
                    const auto target_ns_rows = file.by_name.find(target_ns);
                    for (const auto ns_row : target_ns_rows) {
                        if (defs.kind[ns_row] == extract::DefKind::module &&
                            defs.parent[ns_row] == extract::kNone) {
                            // Found the target namespace, look for the name inside it
                            for (const auto entry : target_entries) {
                                if (defs.parent[entry] == ns_row) {
                                    std::vector<SymRef> t;
                                    SymRef s;
                                    s.file = id;
                                    s.def = entry;
                                    t.push_back(s);
                                    return Outcome::of(std::move(t), graph::Provenance::resolved);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return {};
}

/// Resolve through namespace alias from an included file (transitive)
inline Outcome cpp_namespace_alias_lookup_transitive(const FileRecord& file,
                                                     const extract::FileFacts& facts, FileId id,
                                                     Sid name, Sid /*alias_name*/, Sid alias_target,
                                                     std::uint32_t ref) {
    const auto& defs = facts.defs;
    const auto& refs = facts.refs;

    // Look for the target namespace
    const auto target_rows = file.by_name.find(alias_target);
    for (const auto target_row : target_rows) {
        if (defs.kind[target_row] == extract::DefKind::module &&
            defs.parent[target_row] == extract::kNone) {
            const auto entries = file.by_name.find(name);
            for (const auto entry : entries) {
                if (defs.parent[entry] == target_row &&
                    defs.name_range[entry].bytes.end <= refs.range[ref].bytes.begin) {
                    std::vector<SymRef> t;
                    SymRef s;
                    s.file = id;
                    s.def = entry;
                    t.push_back(s);
                    return Outcome::of(std::move(t), graph::Provenance::resolved);
                }
            }
        }
    }
    return {};
}

/// Resolve a name in a namespace (for cross-file transitive using directives)
/// This is used when a using directive from an included file makes names visible in the TU
inline Outcome cpp_namespace_lookup_cross_file(const FileRecord& file,
                                               const extract::FileFacts& facts, FileId id,
                                               std::string_view name, std::string_view name_space) {
    const auto& defs = facts.defs;

    // Find the namespace using file's string store
    Sid name_space_ref = file.ws->strings.intern(name_space);
    Sid name_ref = file.ws->strings.intern(name);

    const auto ns_rows = file.by_name.find(name_space_ref);
    for (const auto ns_row : ns_rows) {
        if (defs.kind[ns_row] == extract::DefKind::module &&
            defs.parent[ns_row] == extract::kNone) {
            // Found the namespace, look for the name inside it
            const auto entries = file.by_name.find(name_ref);
            for (const auto entry : entries) {
                if (defs.parent[entry] == ns_row) {
                    std::vector<SymRef> t;
                    SymRef s;
                    s.file = id;
                    s.def = entry;
                    t.push_back(s);
                    return Outcome::of(std::move(t), graph::Provenance::resolved);
                }
            }
        }
    }
    return {};
}

/// Resolve through inline namespace from an included file (transitive)
inline Outcome cpp_inline_namespace_lookup_transitive(
    const FileRecord& file, const extract::FileFacts& facts, FileId id, std::string_view name,
    std::string_view /*name_space*/, std::string_view inline_ns_name, std::uint32_t ref) {
    const auto& defs = facts.defs;
    const auto& refs = facts.refs;

    // Look for the inline namespace using file's string store
    Sid inline_ns_ref = file.ws->strings.intern(inline_ns_name);
    Sid name_ref = file.ws->strings.intern(name);

    const auto inline_rows = file.by_name.find(inline_ns_ref);
    for (const auto inline_row : inline_rows) {
        if (defs.kind[inline_row] == extract::DefKind::module &&
            defs.parent[inline_row] == extract::kNone) {
            const auto entries = file.by_name.find(name_ref);
            for (const auto entry : entries) {
                if (defs.parent[entry] == inline_row &&
                    defs.name_range[entry].bytes.end <= refs.range[ref].bytes.begin) {
                    std::vector<SymRef> t;
                    SymRef s;
                    s.file = id;
                    s.def = entry;
                    t.push_back(s);
                    return Outcome::of(std::move(t), graph::Provenance::resolved);
                }
            }
        }
    }
    return {};
}

/// Resolve through inline namespace (e.g., inline namespace v1 { int f(); } a::f() finds a::v1::f)
inline Outcome cpp_inline_namespace_lookup(const FileRecord& file, const extract::FileFacts& facts,
                                           FileId id, std::string_view name,
                                           std::string_view name_space, std::uint32_t /*ref*/) {
    const auto& defs = facts.defs;
    // Find the outer namespace using file's string store
    Sid name_space_ref = file.ws->strings.intern(name_space);
    Sid name_ref = file.ws->strings.intern(name);

    const auto outer_rows = file.by_name.find(name_space_ref);
    for (const auto outer_row : outer_rows) {
        if (defs.kind[outer_row] == extract::DefKind::module &&
            defs.parent[outer_row] == extract::kNone) {
            // Check if this namespace has an inline namespace
            for (std::size_t i = 0; i < file.inline_namespace_name.size(); ++i) {
                if (file.ws->strings.str(file.inline_namespace_name[i]) == name_space) {
                    Sid inline_ns = file.inline_namespace_inline_keyword[i];
                    // Look for the name in the inline namespace
                    const auto inline_rows = file.by_name.find(inline_ns);
                    for (const auto inline_row : inline_rows) {
                        if (defs.kind[inline_row] == extract::DefKind::module &&
                            defs.parent[inline_row] == extract::kNone) {
                            const auto entries = file.by_name.find(name_ref);
                            for (const auto entry : entries) {
                                if (defs.parent[entry] == inline_row) {
                                    std::vector<SymRef> t;
                                    SymRef s;
                                    s.file = id;
                                    s.def = entry;
                                    t.push_back(s);
                                    return Outcome::of(std::move(t), graph::Provenance::resolved);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return {};
}

/// Resolve using-enum (using enum E; makes E::VAL visible as VAL)
inline Outcome cpp_using_enum_lookup(const FileRecord& file, const extract::FileFacts& facts,
                                     FileId id, std::string_view name, std::string_view enum_name,
                                     std::uint32_t /*ref*/) {
    const auto& defs = facts.defs;
    // Find the using-enum declaration
    for (std::size_t i = 0; i < file.using_enum_name.size(); ++i) {
        if (file.ws->strings.str(file.using_enum_name[i]) == enum_name) {
            // Look for the name in the enum
            Sid enum_ref = file.ws->strings.intern(enum_name);
            Sid name_ref = file.ws->strings.intern(name);
            const auto enum_rows = file.by_name.find(enum_ref);
            for (const auto enum_row : enum_rows) {
                if (defs.kind[enum_row] == extract::DefKind::module &&
                    defs.parent[enum_row] == extract::kNone) {
                    const auto entries = file.by_name.find(name_ref);
                    for (const auto entry : entries) {
                        if (defs.parent[entry] == enum_row) {
                            std::vector<SymRef> t;
                            SymRef s;
                            s.file = id;
                            s.def = entry;
                            t.push_back(s);
                            return Outcome::of(std::move(t), graph::Provenance::resolved);
                        }
                    }
                }
            }
        }
    }
    return {};
}

/// Resolve class-scope using declaration (using Base::f;)
inline Outcome cpp_class_using_lookup(const FileRecord& file, const extract::FileFacts& facts,
                                      FileId id, std::string_view /*name*/,
                                      std::string_view target_name, std::uint32_t /*ref*/) {
    const auto& defs = facts.defs;
    // Find the target name (e.g., Base::f)
    Sid target_ref = file.ws->strings.intern(target_name);
    const auto target_rows = file.by_name.find(target_ref);
    for (const auto target_row : target_rows) {
        if (defs.kind[target_row] == extract::DefKind::function ||
            defs.kind[target_row] == extract::DefKind::method) {
            // Found the target, return it
            std::vector<SymRef> t;
            SymRef s;
            s.file = id;
            s.def = target_row;
            t.push_back(s);
            return Outcome::of(std::move(t), graph::Provenance::resolved);
        }
    }
    return {};
}

/// Resolve block-scope using in lambdas/nested classes
inline Outcome cpp_block_using_lookup(const FileRecord& file, const extract::FileFacts& facts,
                                      FileId id, std::string_view name,
                                      std::string_view /*name_space*/, std::uint32_t ref) {
    const auto& defs = facts.defs;
    const auto& refs = facts.refs;
    // Check if we're inside a block that has a using directive/declaration
    for (std::size_t i = 0; i < file.block_using_scope.size(); ++i) {
        const auto& scope = file.block_using_scope[i];
        // Check if the reference is within this block scope
        if (refs.range[ref].bytes.begin >= scope.begin && refs.range[ref].bytes.end <= scope.end) {
            Sid name_ref = file.ws->strings.intern(name);
            if (file.block_using_is_decl[i]) {
                // Using declaration: using foo::bar;
                Sid target_ref = file.block_using_namespace[i];
                const auto target_rows = file.by_name.find(target_ref);
                for (const auto target_row : target_rows) {
                    if (defs.kind[target_row] == extract::DefKind::module &&
                        defs.parent[target_row] == extract::kNone) {
                        const auto entries = file.by_name.find(name_ref);
                        for (const auto entry : entries) {
                            if (defs.parent[entry] == target_row) {
                                std::vector<SymRef> t;
                                SymRef s;
                                s.file = id;
                                s.def = entry;
                                t.push_back(s);
                                return Outcome::of(std::move(t), graph::Provenance::resolved);
                            }
                        }
                    }
                }
            } else {
                // Using directive: using namespace foo;
                Sid ns_ref = file.block_using_namespace[i];
                const auto ns_rows = file.by_name.find(ns_ref);
                for (const auto ns_row : ns_rows) {
                    if (defs.kind[ns_row] == extract::DefKind::module &&
                        defs.parent[ns_row] == extract::kNone) {
                        const auto entries = file.by_name.find(name_ref);
                        for (const auto entry : entries) {
                            if (defs.parent[entry] == ns_row) {
                                std::vector<SymRef> t;
                                SymRef s;
                                s.file = id;
                                s.def = entry;
                                t.push_back(s);
                                return Outcome::of(std::move(t), graph::Provenance::resolved);
                            }
                        }
                    }
                }
            }
        }
    }
    return {};
}

/// ADL (Argument-Dependent Lookup) for C++
inline Outcome cpp_adl_lookup(const FileRecord& file, const extract::FileFacts& facts, FileId id,
                              Sid name, std::vector<Sid> arg_types, std::uint32_t /*ref*/) {
    const auto& defs = facts.defs;
    // For each argument type, look in its associated namespaces
    for (Sid arg_type : arg_types) {
        const auto type_rows = file.by_name.find(arg_type);
        for (const auto type_row : type_rows) {
            if (defs.kind[type_row] == extract::DefKind::module &&
                defs.parent[type_row] == extract::kNone) {
                // Look for the function name in this namespace
                const auto entries = file.by_name.find(name);
                for (const auto entry : entries) {
                    if (defs.kind[entry] == extract::DefKind::function &&
                        defs.parent[entry] == type_row) {
                        std::vector<SymRef> t;
                        SymRef s;
                        s.file = id;
                        s.def = entry;
                        t.push_back(s);
                        return Outcome::of(std::move(t), graph::Provenance::resolved);
                    }
                }
            }
        }
    }
    return {};
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP