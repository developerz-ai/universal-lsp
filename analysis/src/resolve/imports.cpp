// Import resolution implementations for each language.
// The public entry is resolve_import(); the detail:: namespace holds per-language helpers.
#include "analysis/resolve/imports.hpp"

#include "analysis/extract/rules.hpp"
#include "analysis/resolve/project_config.hpp"
#include "analysis/resolve/types.hpp"
#include "file_set.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "qualified_names.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

namespace detail {

bool add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out) {
    auto id = files.find(path);
    if (id) {
        out.push_back(*id);
        return true;
    }
    return false;
}

ImportResolution resolve_python(const ImportRequest& r, const FileSet& files,
                                const ImportConfig& config, Workspace& ws) {
    (void)config;
    ImportResolution out;
    out.external = true;
    if (r.spec.empty())
        return out;

    // Get the first file's package or path
    std::string_view base = "";
    if (!ws.records.empty()) {
        const auto& first_rec = ws.records[0];
        if (first_rec.package != 0) {
            base = ws.strings.str(first_rec.package);
        } else {
            base = files.path(first_rec.id);
            auto slash = base.find_last_of('/');
            if (slash != std::string_view::npos)
                base = base.substr(0, slash);
        }
    }
    std::string_view name = r.spec;

    // Try as a relative import first
    if (name.starts_with(".")) {
        // Relative import: count dots, go up that many dirs
        std::size_t dots = 0;
        while (dots < name.size() && name[dots] == '.')
            ++dots;
        std::string_view rest = name.substr(dots);
        if (!rest.empty() && rest[0] == '.')
            rest.remove_prefix(1);

        std::string_view importer_path = files.path(r.importer);
        auto slash = importer_path.find_last_of('/');
        std::string_view dir =
            (slash == std::string_view::npos) ? "" : importer_path.substr(0, slash);

        for (std::size_t i = 1; i < dots; ++i) {
            slash = dir.find_last_of('/');
            dir = (slash == std::string_view::npos) ? "" : dir.substr(0, slash);
        }

        std::string stem = std::string(dir);
        if (!stem.empty() && !rest.empty())
            stem += "/";
        stem += rest;
        std::replace(stem.begin(), stem.end(), '.', '/');
        add_if(files, stem + ".py", out.targets);
        add_if(files, stem + "/__init__.py", out.targets);
    } else {
        // Absolute import: try under base package
        std::string stem = std::string(base);
        if (!stem.empty())
            stem += ".";
        stem += name;
        std::replace(stem.begin(), stem.end(), '.', '/');
        add_if(files, stem + ".py", out.targets);
        add_if(files, stem + "/__init__.py", out.targets);
    }

    out.wildcard = r.wildcard;
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_java(const ImportRequest& r, const FileSet& files,
                              const ImportConfig& config, Workspace& ws) {
    (void)config;
    ImportResolution out;
    out.external = true;
    if (r.spec.empty())
        return out;

    std::string_view spec = r.spec;

    // Handle wildcard: com.foo.*
    if (r.wildcard) {
        std::string_view base = spec;
        if (!base.empty() && base.back() == '*')
            base.remove_suffix(1);
        if (!base.empty() && base.back() == '.')
            base.remove_suffix(1);

        for (std::size_t i = 0; i < ws.records.size(); ++i) {
            if (ws.records[i].language != "java")
                continue;
            std::string_view path = files.path(FileId{static_cast<std::uint32_t>(i)});
            if (path.ends_with(".java")) {
                path.remove_suffix(5);
                if (path.starts_with(base)) {
                    out.targets.push_back(FileId{static_cast<std::uint32_t>(i)});
                }
            }
        }
        out.wildcard = true;
        out.external = out.targets.empty();
        return out;
    }

    // Single type import
    std::string stem = std::string(spec);
    std::replace(stem.begin(), stem.end(), '.', '/');
    add_if(files, stem + ".java", out.targets);
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_csharp(const ImportRequest& r, const FileSet& files,
                                const ImportConfig& config, Workspace& ws) {
    (void)config;
    ImportResolution out;
    out.external = true;
    if (r.spec.empty())
        return out;

    std::string_view spec = r.spec;

    // C# uses namespaces, not file paths directly. We match by namespace.
    for (std::size_t i = 0; i < ws.records.size(); ++i) {
        if (ws.records[i].language != "csharp")
            continue;
        std::string_view path = files.path(FileId{static_cast<std::uint32_t>(i)});
        auto slash = path.find_last_of('/');
        auto dot = path.find_last_of('.');
        std::string_view stem = (slash == std::string_view::npos ? path : path.substr(slash + 1));
        if (dot != std::string_view::npos)
            stem = stem.substr(0, stem.size() - (path.size() - dot));
        if (stem == spec) {
            out.targets.push_back(FileId{static_cast<std::uint32_t>(i)});
        }
    }
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_jvm_php(const ImportRequest& r, const FileSet& files,
                                 const ImportConfig& config, Workspace& ws) {
    (void)config;
    ImportResolution out;
    out.external = true;
    if (r.spec.empty())
        return out;

    std::string_view spec = r.spec;

    // Handle wildcard: com.foo.*
    if (r.wildcard) {
        std::string_view base = spec;
        if (!base.empty() && base.back() == '*')
            base.remove_suffix(1);
        if (!base.empty() && base.back() == '.')
            base.remove_suffix(1);

        for (std::size_t i = 0; i < ws.records.size(); ++i) {
            if (ws.records[i].language != "java")
                continue;
            std::string_view path = files.path(FileId{static_cast<std::uint32_t>(i)});
            if (path.ends_with(".java")) {
                path.remove_suffix(5);
                if (path.starts_with(base)) {
                    out.targets.push_back(FileId{static_cast<std::uint32_t>(i)});
                }
            }
        }
        out.wildcard = true;
        out.external = out.targets.empty();
        return out;
    }

    // Single type import
    std::string stem = std::string(spec);
    std::replace(stem.begin(), stem.end(), '.', '/');
    add_if(files, stem + ".java", out.targets);
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_rust(const ImportRequest& r, const FileSet& files,
                              const ImportConfig& config, Workspace& ws) {
    (void)config;
    ImportResolution out;
    out.external = true;
    if (r.spec.empty())
        return out;

    std::string_view spec = r.spec;

    // Handle wildcard: foo::*
    if (r.wildcard) {
        std::string_view base = spec;
        if (!base.empty() && base.back() == '*')
            base.remove_suffix(1);
        if (!base.empty() && base.ends_with("::"))
            base.remove_suffix(2);

        for (std::size_t i = 0; i < ws.records.size(); ++i) {
            if (ws.records[i].language != "rust")
                continue;
            std::string_view path = files.path(FileId{static_cast<std::uint32_t>(i)});
            if (path.ends_with(".rs")) {
                path.remove_suffix(3);
                if (path.starts_with(base)) {
                    out.targets.push_back(FileId{static_cast<std::uint32_t>(i)});
                }
            }
        }
        out.wildcard = true;
        out.external = out.targets.empty();
        return out;
    }

    // Single item import
    std::string stem = std::string(spec);
    std::replace(stem.begin(), stem.end(), ':', '/');
    add_if(files, stem + ".rs", out.targets);
    out.wildcard = r.wildcard;
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_go(const ImportRequest& r, const FileSet& files,
                            const ImportConfig& config, Workspace& ws) {
    (void)config;
    ImportResolution out;
    out.external = true;
    if (r.spec.empty())
        return out;

    std::string_view module = r.spec;

    // Go imports are resolved by module path; we just match by prefix.
    for (std::size_t i = 0; i < ws.records.size(); ++i) {
        if (ws.records[i].language != "go")
            continue;
        std::string_view path = files.path(FileId{static_cast<std::uint32_t>(i)});
        if (path.starts_with(module)) {
            out.targets.push_back(FileId{static_cast<std::uint32_t>(i)});
        }
    }
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_js_ts(const ImportRequest& r, const FileSet& files,
                               const ImportConfig& config, Workspace& ws) {
    (void)config;
    (void)ws;
    ImportResolution out;
    out.external = true;
    if (r.spec.empty())
        return out;

    std::string_view spec = r.spec;

    // Relative import
    if (spec.starts_with(".")) {
        std::string_view importer_path = files.path(r.importer);
        auto slash = importer_path.find_last_of('/');
        std::string_view dir =
            (slash == std::string_view::npos) ? "" : importer_path.substr(0, slash);

        std::string stem = std::string(dir);
        if (!stem.empty() && spec.size() > 1)
            stem += "/";
        if (spec.size() > 2) {
            stem += spec.substr(spec[1] == '/' ? 2 : 1);
        }
        add_if(files, stem + ".js", out.targets);
        add_if(files, stem + ".ts", out.targets);
        add_if(files, stem + "/index.js", out.targets);
        add_if(files, stem + "/index.ts", out.targets);
        out.external = out.targets.empty();
        return out;
    }

    // Bare specifier: node module or external
    out.external = true;
    return out;
}

ImportResolution resolve_lua(const ImportRequest& r, const FileSet& files,
                             const ImportConfig& config, Workspace& ws) {
    (void)config;
    (void)ws;
    ImportResolution out;
    out.external = true;
    if (r.spec.empty())
        return out;

    std::string_view spec = r.spec;

    // Lua require: try as path first
    std::string stem = std::string(spec);
    std::replace(stem.begin(), stem.end(), '.', '/');
    add_if(files, stem + ".lua", out.targets);
    add_if(files, stem + "/init.lua", out.targets);
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_ruby(const ImportRequest& r, const FileSet& files,
                              const ImportConfig& config, Workspace& ws) {
    (void)config;
    (void)ws;
    ImportResolution out;
    out.external = true;
    if (r.spec.empty())
        return out;

    std::string_view spec = r.spec;

    // Ruby require: try relative to load path
    std::string stem = std::string(spec);
    add_if(files, stem + ".rb", out.targets);
    out.external = out.targets.empty();
    return out;
}

} // namespace detail

void index_namespace_import_scopes(FileRecord& record) {
    // Placeholder implementation - namespace import scopes are indexed during
    // resolution in lookup.cpp
    (void)record;
}

ImportResolution detail::resolve_import(const ImportRequest& request, Workspace& ws) {
    ImportResolution result;

    // Determine which resolver to use based on language
    const FileRecord* rec = &ws.records[static_cast<std::size_t>(request.importer)];
    std::string_view lang = rec->language;

    ImportConfig config;
    config.include_dirs_for = [](FileId) { return std::vector<std::string>{}; };

    if (lang == "cpp" || lang == "c") {
        // C/C++ includes are handled by resolve_c
        InternalImportRequest internal_request;
        internal_request.importer = request.importer;
        internal_request.spec = ws.strings.intern(request.spec);
        // Convert bound names to Sids
        internal_request.bound.reserve(request.bound.size());
        for (std::string_view b : request.bound) {
            internal_request.bound.push_back(ws.strings.intern(b));
        }
        internal_request.wildcard = request.wildcard;
        internal_request.reexport = request.reexport;
        internal_request.namespace_directive = request.namespace_directive;
        internal_request.namespace_alias = request.namespace_alias;
        internal_request.is_namespace_alias_decl = request.is_namespace_alias_decl;
        result = detail::resolve_c(internal_request, ws.files, ws.config, ws);
    } else if (lang == "python") {
        result = detail::resolve_python(request, ws.files, config, ws);
    } else if (lang == "java") {
        result = detail::resolve_java(request, ws.files, config, ws);
    } else if (lang == "csharp") {
        result = detail::resolve_csharp(request, ws.files, config, ws);
    } else if (lang == "php") {
        result = detail::resolve_jvm_php(request, ws.files, config, ws);
    } else if (lang == "rust") {
        result = detail::resolve_rust(request, ws.files, config, ws);
    } else if (lang == "go") {
        result = detail::resolve_go(request, ws.files, config, ws);
    } else if (lang == "javascript" || lang == "typescript") {
        result = detail::resolve_js_ts(request, ws.files, config, ws);
    } else if (lang == "lua") {
        result = detail::resolve_lua(request, ws.files, config, ws);
    } else if (lang == "ruby") {
        result = detail::resolve_ruby(request, ws.files, config, ws);
    } else {
        result.external = true;
    }

    return result;
}

void detail::watch_import(Workspace& ws, std::string_view language, std::string_view spec,
                          ImportResolution& imp, FlatSet<Sid>& consulted) {
    // Placeholder - watch import is used for dependency tracking
    (void)ws;
    (void)language;
    (void)spec;
    (void)imp;
    (void)consulted;
}

std::vector<ImportInfo> collect_using_from_includes(FileId file, const FileSet& /*files*/,
                                                    const std::vector<FileRecord>& records) {
    std::vector<ImportInfo> result;

    if (file >= records.size()) {
        return result;
    }

    const auto& record = records[static_cast<std::size_t>(file)];

    // Traverse the include graph: follow includes from this file
    std::vector<FileId> worklist;
    std::vector<bool> visited(records.size(), false);

    // Start with direct includes
    for (FileId inc : record.includes) {
        if (static_cast<std::size_t>(inc) < records.size() &&
            !visited[static_cast<std::size_t>(inc)]) {
            worklist.push_back(inc);
            visited[static_cast<std::size_t>(inc)] = true;
        }
    }

    // Also follow included_by if this is a header (transitive closure through TU)
    // For TU root files, we want to see all includes in the chain
    if (record.is_tu_root) {
        // For TU root, also check what includes this file directly
        // Actually, the TU root has the full include chain through its includes
    }

    // BFS through the include graph to collect using directives
    while (!worklist.empty()) {
        FileId current = worklist.back();
        worklist.pop_back();

        if (static_cast<std::size_t>(current) >= records.size()) {
            continue;
        }

        const auto& current_rec = records[static_cast<std::size_t>(current)];

        // Collect namespace-scope using directives from this included file
        // Use the namespace_directives from the surface facts
        const auto& surface = current_rec.surface();
        const auto& directives = surface.namespace_directives;
        for (std::size_t i = 0; i < directives.name.size(); ++i) {
            std::string_view ns_spec = surface.str(directives.name[i]);
            // Check if this is an alias by looking at the namespace_aliases
            bool is_alias = false;
            Sid alias_name = 0;
            for (std::size_t j = 0; j < surface.namespace_aliases.alias_name.size(); ++j) {
                if (surface.str(surface.namespace_aliases.alias_name[j]) == ns_spec) {
                    is_alias = true;
                    alias_name = current_rec.ws->strings.intern(ns_spec);
                    break;
                }
            }

            if (is_alias) {
                result.push_back({.file = current,
                                  .namespace_alias = alias_name,
                                  .is_namespace_alias_decl = true,
                                  .spec = current_rec.ws->strings.intern(ns_spec),
                                  .bound = {},
                                  .wildcard = false,
                                  .reexport = false});
            } else {
                result.push_back({.file = current,
                                  .namespace_alias = 0,
                                  .is_namespace_alias_decl = false,
                                  .spec = current_rec.ws->strings.intern(ns_spec),
                                  .bound = {},
                                  .wildcard = false,
                                  .reexport = false});
            }
        }

        // Continue traversal through this file's includes
        for (FileId inc : current_rec.includes) {
            if (static_cast<std::size_t>(inc) < records.size() &&
                !visited[static_cast<std::size_t>(inc)]) {
                worklist.push_back(inc);
                visited[static_cast<std::size_t>(inc)] = true;
            }
        }
    }

    return result;
}

} // namespace ulsp::analysis::resolve