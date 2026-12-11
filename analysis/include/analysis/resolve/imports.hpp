#ifndef ULSP_ANALYSIS_INCLUDE_ANALYSIS_RESOLVE_IMPORTS_HPP
#define ULSP_ANALYSIS_INCLUDE_ANALYSIS_RESOLVE_IMPORTS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/project_config.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"
#include "graph-lite/core.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

// Forward declaration to break circular dependency
struct Workspace;
struct FileRecord;
class FileSet;
struct ProjectConfig;

// FileId is defined in types.hpp as using FileId = std::uint32_t

/// External request to resolve an import statement (uses string views from source).
struct ImportRequest {
    FileId importer;
    std::string_view spec;
    /// The names the statement binds (`from . import a, b`): Python binds
    /// submodules this way, so they can be files themselves.
    std::span<const std::string_view> bound;
    /// Rust: how many inline `mod x { }` blocks enclose the `use`; `super`
    /// leaves those before it leaves the file.
    std::uint32_t inline_modules = 0;
    /// For C++: true if this is a namespace directive (`using namespace X;`)
    bool namespace_directive = false;
    /// For C++: the namespace alias this directive uses (e.g., "fs" for `using namespace fs;`)
    Sid namespace_alias = 0;
    /// For C++: true if this is a namespace alias declaration
    bool is_namespace_alias_decl = false;
    /// Re-export flag
    bool reexport = false;
    /// Wildcard import flag (e.g., `import *`)
    bool wildcard = false;
    /// Language for JVM/PHP
    std::string language;
};

/// Opaque handle to a resolved edge batch.
struct ResolvedBatch {
    std::vector<std::pair<FileId, std::uint32_t>> targets;
    std::uint32_t external = 0;
    std::uint32_t over_cap = 0;
    std::uint32_t parked = 0;
    std::uint32_t wildcard = 0;
};

/// Internal request to resolve an import statement (uses interned Sids).
struct InternalImportRequest {
    FileId importer;
    Sid spec;               // The import spec string (e.g., "foo.bar", "foo.bar.*")
    std::vector<Sid> bound; // Bound names from the import
    bool wildcard = false;
    bool reexport = false;
    bool namespace_directive = false;
    /// For C++: the namespace alias this directive uses (e.g., "fs" for `using namespace fs;`)
    Sid namespace_alias = 0;
    /// For C++: true if this is a namespace alias declaration
    bool is_namespace_alias_decl = false;
};

/// C++ namespace alias information for resolution
struct CppNamespaceAlias {
    Sid alias_name;       // e.g., "fs"
    Sid target_namespace; // e.g., "std::filesystem"
    extract::Span range;
};

/// C++ inline namespace information for resolution
struct CppInlineNamespace {
    Sid namespace_name; // e.g., "a"
    Sid inline_ns_name; // e.g., "v1"
    extract::Span range;
};

/// C++ using-enum information for resolution
struct CppUsingEnum {
    Sid enum_name; // e.g., "base::E"
    extract::Span range;
    std::uint32_t scope_def; // the class/enum scope this appears in
};

/// C++ class-scope using declaration: using Base::f;
struct CppClassUsing {
    Sid target_name; // e.g., "Base::f"
    extract::Span range;
    std::uint32_t scope_def; // the class scope this appears in
};

/// C++ block-scope using directive/declaration
struct CppBlockScopeUsing {
    extract::Span scope; // block scope [begin, end)
    Sid name_space;      // namespace being used
    extract::Span statement;
    bool is_declaration; // true = using declaration, false = using directive
};

/// Information about a using directive/declaration from an included file
struct ImportInfo {
    FileId file;
    Sid namespace_alias;
    bool is_namespace_alias_decl;
    Sid spec;
    std::vector<Sid> bound;
    bool wildcard;
    bool reexport;
};

/// Files known to the index. The full implementation is in file_set.hpp.
class FileSet;

/// Project configuration (include dirs, etc.) - passed from the engine.
struct ImportConfig {
    /// Include directories for a given file.
    std::vector<std::string> (*include_dirs_for)(FileId);
};

/// Resolve a C/C++ #include.
ImportResolution resolve_c(const InternalImportRequest& r, const FileSet& files,
                           const ImportConfig& config, Workspace& ws);

/// Resolve a Python import.
ImportResolution resolve_python(const ImportRequest& r, const FileSet& files,
                                const ImportConfig& config, Workspace& ws);

/// Resolve a Java import.
ImportResolution resolve_java(const ImportRequest& r, const FileSet& files,
                              const ImportConfig& config, Workspace& ws);

/// Resolve a C# import.
ImportResolution resolve_csharp(const ImportRequest& r, const FileSet& files,
                                const ImportConfig& config, Workspace& ws);

/// Resolve a PHP / JVM style import.
ImportResolution resolve_jvm_php(const ImportRequest& r, const FileSet& files,
                                 const ImportConfig& config, Workspace& ws);

/// Resolve a Rust use statement.
ImportResolution resolve_rust(const ImportRequest& r, const FileSet& files,
                              const ImportConfig& config, Workspace& ws);

/// Resolve a Go import.
ImportResolution resolve_go(const ImportRequest& r, const FileSet& files,
                            const ImportConfig& config, Workspace& ws);

/// Resolve a JavaScript/TypeScript import.
ImportResolution resolve_js_ts(const ImportRequest& r, const FileSet& files,
                               const ImportConfig& config, Workspace& ws);

/// Resolve a Lua require.
ImportResolution resolve_lua(const ImportRequest& r, const FileSet& files,
                             const ImportConfig& config, Workspace& ws);

/// Resolve a Ruby require.
ImportResolution resolve_ruby(const ImportRequest& r, const FileSet& files,
                              const ImportConfig& config, Workspace& ws);

/// Public entry point for import resolution.
ImportResolution resolve_import(const ImportRequest& request, Workspace& ws);

/// Build the translation unit's include graph for C++ namespace lookup.
/// Returns a map from each file to the set of files it transitively includes.
std::vector<std::vector<FileId>> build_include_graph(const FileRecord& main_file,
                                                     const FileSet& files,
                                                     const std::vector<FileRecord>& records);

/// Collect all using directives/declarations from the include graph for a given file.
/// This propagates using directives through the TU's include chain.
std::vector<ImportInfo> collect_using_from_includes(FileId file, const FileSet& files,
                                                    const std::vector<FileRecord>& records);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_INCLUDE_ANALYSIS_RESOLVE_IMPORTS_HPP