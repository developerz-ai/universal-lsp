// The workspace's C# compilation projects, from their project files read as data
// (msbuild.hpp): which projects compile a file, and whether a namespace is under a
// global using in them — a `<Using>` item, the SDK's implicit usings, or a
// `global using N;` in a source file the same project compiles.
//
// A project is a .csproj; the nearest Directory.Build.props and Directory.Build.targets
// at or above its directory are read as part of it, before and after its own body, as
// MSBuild imports them. SDK-style default items: every .cs file under the project's
// directory but its own bin/ and obj/ (a nested project's files included: MSBuild's
// glob does not stop there), then Compile Include/Remove in document order. Whatever
// a document says that is not modelled (a condition, a property reference, an import,
// a target, an SDK whose implicit usings are not listed here) answers `maybe`.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CSHARP_PROJECTS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CSHARP_PROJECTS_HPP

#include "engine/core/error.hpp"
#include "msbuild.hpp"

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class CSharpProjects {
public:
    /// *.csproj, Directory.Build.props, Directory.Build.targets.
    static bool is_config(std::string_view path) noexcept;

    /// Replaces the document at `path`. One that does not read is kept as a document
    /// of unknown content (its projects answer `maybe`) and fails with ConfigError.
    core::Result<bool> set(std::string_view path, std::string_view content);
    void remove(std::string_view path);

    /// Whether the project at `project` (a .csproj path) compiles `file`. Throws
    /// InvariantError for a path that is not a project's.
    Tri member(std::string_view project, std::string_view file) const;

    /// Whether `space` is under a global using where `file` is compiled. `holders`:
    /// the source files with a `global using space;`. With no project file in the
    /// workspace, or for a file no project compiles, a holder anywhere makes it
    /// `maybe` (what compiles the file is not known); yes only when every project
    /// that may compile `file` does compile it and has the using, no when none has.
    Tri scope(std::string_view file, std::string_view space,
              std::span<const std::string_view> holders) const;

private:
    struct Project {
        std::string path;
        std::string dir;
        /// Directory.Build.props, the .csproj, Directory.Build.targets: null when absent.
        const MsBuildDoc* docs[3] = {nullptr, nullptr, nullptr};
    };

    /// The projects and the Directory.Build files each reads, after a document changed.
    void link();
    Tri member(const Project& p, std::string_view file) const;
    Tri default_item(const Project& p, std::string_view file) const;
    Tri usings(const Project& p, std::string_view space) const;
    Tri implicit_using(const Project& p, std::string_view space) const;
    /// Whether `file` is under a global using of `space` in `p`.
    Tri scope_in(const Project& p, std::string_view space,
                 std::span<const std::string_view> holders) const;

    std::map<std::string, MsBuildDoc, std::less<>> docs_;
    std::vector<Project> projects_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CSHARP_PROJECTS_HPP
