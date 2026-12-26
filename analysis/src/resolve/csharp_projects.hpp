// The workspace's C# compilation projects, from their project files read as data
// (msbuild.hpp): which projects compile a file, and whether a namespace is under a
// global using in them — a `<Using>` item, the SDK's implicit usings, or a
// `global using N;` in a source file the same project compiles.
//
// A project is a .csproj; the nearest Directory.Build.props and Directory.Build.targets
// at or above its directory are read as part of it, before and after its own body, as
// MSBuild imports them. SDK-style default items: every .cs file under the project's
// directory but its own bin/ and obj/ (a nested project's files included: MSBuild's
// glob does not stop there), then Compile Include/Remove in document order, then
// what targets do (they run after evaluation). The Directory.Build files are SDK
// imports: a project of no SDK reads neither, and their import switches
// (ImportDirectoryBuildTargets, the *Path properties) are honoured or, computed,
// answer `maybe`. Whatever a document says that is not modelled (a condition, a
// property reference, an import, a target, an SDK whose implicit usings are not
// listed here) answers `maybe`.
//
// Documents are linked to their projects once per change, before the next question:
// loading N documents is linear, not N relinks.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CSHARP_PROJECTS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CSHARP_PROJECTS_HPP

#include "engine/core/error.hpp"
#include "msbuild.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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
    Tri member(std::string_view project, std::string_view file);

    /// Whether `space` is under a global using where `file` is compiled. `holders`:
    /// the source files with a `global using space;`. With no project file in the
    /// workspace, or for a file no project compiles, a holder anywhere makes it
    /// `maybe` (what compiles the file is not known); yes only when every project
    /// that may compile `file` does compile it and has the using, no when none has.
    Tri scope(std::string_view file, std::string_view space,
              std::span<const std::string_view> holders);

    /// Whether the compilations of `file` see what `declared_in` declares (`internal`:
    /// visible to its own assembly only). yes with no project file (one compilation),
    /// for the same file, or when some project compiles `file` for certain and every
    /// project that may compile it compiles `declared_in` too or — not `internal` —
    /// has a <ProjectReference> read for certain to a project that does. maybe otherwise,
    /// never no: a package, a <Reference>, a transitive or computed reference, or
    /// InternalsVisibleTo may show it, and none is modelled.
    Tri visible(std::string_view file, std::string_view declared_in, bool internal);

    /// How near the project of one file is to that of another, by all the project files say:
    /// less than visible() proves, and an answer where that has none.
    enum class Kin : std::uint8_t {
        none,   ///< No reference, direct or not, leads there.
        maybe,  ///< Not told: a file of no project, a project that imports a file, or a path
                ///< behind a `$(Property)` that several end in.
        linked, ///< A chain of references leads there: by path, whatever `$(Property)` it
                ///< starts with, or by the name of a package or an assembly.
        own,    ///< One project compiles both; or no project has either.
    };

    /// The projects that compile `file`: that of the nearest directory with one, and those
    /// that include it. One number for all files of the same ones, until a document changes.
    std::uint32_t compiled_by(std::string_view file);
    /// How the projects `here` are to the projects `there` (compiled_by). What a
    /// Directory.Build file imports is taken to name no reference: it stands for every
    /// project below it. csharp_kin.cpp.
    Kin kin(std::uint32_t here, std::uint32_t there);

private:
    struct Project {
        std::string path;
        std::string dir;
        /// Directory.Build.props, the .csproj, Directory.Build.targets: null when absent.
        const MsBuildDoc* docs[3] = {nullptr, nullptr, nullptr};
        /// The projects (indexes in projects_) it references for certain.
        std::vector<std::size_t> referenced = {};
        /// The projects a reference may name, whatever condition it stands under.
        std::vector<std::size_t> named = {};
        /// Those of a name that several projects have, behind a `$(Property)` or alone.
        std::vector<std::size_t> perhaps = {};
        /// The project's own file imports another, or names a reference that is not read.
        bool vague = false;
    };

    /// The projects and the Directory.Build files each reads, once after documents
    /// changed.
    void link();
    void link_if_stale();
    /// Each project's `referenced`, from its ProjectReference items: a literal path is
    /// looked up, not matched against every project.
    void index_references();
    Tri member(const Project& p, std::string_view file) const;
    Tri default_item(const Project& p, std::string_view file) const;
    Tri usings(const Project& p, std::string_view space) const;
    /// Whether `file` is under a global using of `space` in `p`.
    Tri scope_in(const Project& p, std::string_view space,
                 std::span<const std::string_view> holders) const;
    /// Whether `p` references, with a <ProjectReference>, the project at `path`.
    Tri references(const Project& p, std::string_view path) const;
    /// Whether `p`'s compilation sees what `declared_in` declares, for certain.
    bool sees(const Project& p, std::string_view declared_in, bool internal) const;

    // csharp_kin.cpp
    /// `named`, `perhaps` and `vague` of each project, by_dir_ and includes_.
    void read_kin();
    /// Whether `p` compiles `file` by what its files write, in order, whatever they import:
    /// maybe where a path that starts with a `$(Property)` ends as the file's does.
    Tri compiles(const Project& p, std::string_view file) const;

    /// Whether each project is `project` or one a chain of references leads to from it.
    struct Reached {
        std::vector<Tri> projects;
        bool vague = false; // one of them is
    };

    const Reached& reached(std::size_t project);

    std::map<std::string, MsBuildDoc, std::less<>> docs_;
    std::vector<Project> projects_;
    std::map<std::string_view, std::vector<std::size_t>, std::less<>> by_dir_;
    /// The Compile items that projects include, as globs of the workspace's paths, by the
    /// file name they end in; those that end in a wildcard under "".
    std::map<std::string, std::vector<std::pair<std::size_t, std::string>>, std::less<>> includes_;
    /// Projects of one file, ascending: those that compile it, and those that may.
    using Group = std::pair<std::vector<std::size_t>, std::vector<std::size_t>>;
    std::map<Group, std::uint32_t> groups_;  // what compiled_by() told
    std::vector<const Group*> group_;        // the keys of groups_, by their number
    std::map<std::size_t, Reached> reached_; // of the projects asked about
    bool linked_ = true;                     // projects_ reflects docs_
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CSHARP_PROJECTS_HPP
