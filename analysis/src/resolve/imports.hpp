// P1 import resolution: an import spec as written -> the workspace files it
// names. Families with project semantics (tsconfig paths, Python packages,
// Rust crates, Go modules, Java packages, C include dirs) resolve natively;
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

struct ImportResolution {
    std::vector<FileId> targets;
    /// Names nothing in the workspace: a library or the standard library.
    bool external = false;
    /// Brings every top-level name of the targets into scope (C `#include`,
    /// Ruby `require`, Rust `::*`, Python `import *`, Java `.*`).
    bool wildcard = false;
    /// The imported name when the spec renames it (`Shape as BaseShape` ->
    /// `Shape`); empty when the bound name is the imported one.
    std::string original;
    /// The name the import binds when the statement does not say (Go: the
    /// package's last path segment).
    std::string implicit_binding;
};

ImportResolution resolve_import(const ImportRequest& request, const FileSet& files,
                                const ProjectConfig& config);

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

namespace detail {
ImportResolution resolve_js(const ImportRequest& r, const FileSet& files,
                            const ProjectConfig& config);
ImportResolution resolve_rust(const ImportRequest& r, const FileSet& files);
ImportResolution resolve_go(const ImportRequest& r, const FileSet& files,
                            const ProjectConfig& config);
ImportResolution resolve_jvm(const ImportRequest& r, const FileSet& files);
ImportResolution resolve_c(const ImportRequest& r, const FileSet& files,
                           const ProjectConfig& config);
} // namespace detail

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP
