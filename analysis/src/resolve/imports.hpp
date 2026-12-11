// Everything needed to resolve imports: the request, the resolution, the workspace
// and the per-file facts source. Split from resolver.cpp to keep it small.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/facts_source.hpp"
#include "analysis/resolve/imports.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::Span;

// Forward declarations for types defined in imports.hpp
struct Workspace;
struct FileRecord;
class FileSet;
struct ProjectConfig;
class FactsSource;

void index_namespace_import_scopes(FileRecord& record);

class FactsSource;

namespace detail {
void watch_java_bases(Workspace& ws, const FileRecord& record, const FactsSource* previous,
                      FlatSet<FileId>& dirty);
ImportResolution resolve_js(const InternalImportRequest& r, const FileSet& files,
                            const ProjectConfig& config, Workspace& ws);
ImportResolution resolve_import(const ImportRequest& request, Workspace& ws);
ImportResolution resolve_rust(const InternalImportRequest& r, const FileSet& files,
                              const ProjectConfig& config, Workspace& ws);
ImportResolution resolve_go(const InternalImportRequest& r, const FileSet& files,
                            const ProjectConfig& config, Workspace& ws);
/// Appends the file at `path` to `out` when it exists and is not there yet.
bool add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out);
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
ImportResolution resolve_c(const InternalImportRequest& r, const FileSet& files,
                           const ProjectConfig& config, Workspace& ws);
} // namespace detail

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_IMPORTS_HPP