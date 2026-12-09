// P1 import resolution: an import spec as written -> the workspace files it
// names. Families with project semantics (tsconfig paths, Python packages,
// Rust crates, Go modules, Java packages, C include dirs, PHP namespaces by
// composer.json PSR-4) resolve natively;
// every other language by its plugin's `imports.resolvers` table. Either way a
// fixed rule set over the file set and the project's build files
// (project_config) — never a guess across the whole workspace. A spec that
// names nothing in the workspace is `external` (std, node_modules, crates.io):
// not an error, not parked.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP

#include "file_set.hpp"
#include "project_config.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;

struct ImportRequest {
    std::string_view language;
    std::string_view importer;
    std::string_view spec;
    /// The names the statement binds (`from . import a, b`): Python binds
    /// submodules this way, so they can be files themselves.
    std::span<const std::string_view> bound;
    /// Rust: how many inline `mod x { }` blocks enclose the `use`; `super`
    /// leaves those before it leaves the file.
    std::uint32_t inline_modules = 0;
};

ImportResolution resolve_import(const ImportRequest& request, Workspace& ws);

/// Every path segment of a spec: a file whose stem or directory name is one
/// of them may change what the spec resolves to when it appears or vanishes.
std::vector<std::string> import_stems(std::string_view spec);

/// The names `path` can satisfy in import_stems(): its stem, its directory.
std::vector<std::string_view> file_stems(std::string_view path);

/// Languages that see each other's definitions: ts/tsx/js, c/cpp. Others are
/// their own family.
std::string_view family(std::string_view language) noexcept;

/// Zeitwerk: `Shapes::CircleArea` -> "shapes/circle_area".
std::string zeitwerk_path(std::string_view constant);

/// Files Zeitwerk would autoload `constant` from: `lib/<path>.rb` or
/// `app/<any>/<path>.rb`.
std::vector<FileId> zeitwerk_files(std::string_view constant, const FileSet& files);

struct Workspace;
struct FileRecord;

void index_namespace_import_scopes(FileRecord& record);

class FactsSource;

namespace detail {
void watch_java_bases(Workspace& ws, const FileRecord& record, const FactsSource* previous,
                      FlatSet<FileId>& dirty);
ImportResolution resolve_js(const ImportRequest& r, const FileSet& files,
                            const ProjectConfig& config);
ImportResolution resolve_rust(const ImportRequest& r, const FileSet& files);
ImportResolution resolve_go(const ImportRequest& r, const FileSet& files,
                            const ProjectConfig& config);
/// Appends the file at `path` to `out` when it exists and is not there yet.
void add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out);
std::vector<SymRef> csharp_alias_declarations(Workspace& ws, const FileRecord& importer,
                                              std::uint32_t row, Sid name);
ImportResolution resolve_csharp_alias(Workspace& ws, const FileRecord& importer, std::uint32_t row);
ImportResolution resolve_jvm(const ImportRequest& r, Workspace& ws);
void watch_import(Workspace& ws, std::string_view language, std::string_view spec,
                  ImportResolution& imp, FlatSet<Sid>& consulted);
/// PHP `use A\\B\\C`: composer.json PSR-4 rules. A `require` path is the
/// plugin's.
ImportResolution resolve_psr4(const ImportRequest& r, const FileSet& files,
                              const ProjectConfig& config);
ImportResolution resolve_c(const ImportRequest& r, const FileSet& files,
                           const ProjectConfig& config);
} // namespace detail

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP
