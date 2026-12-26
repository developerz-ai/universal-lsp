// The Go modules of the workspace, from its go.mod and go.work files read as data: which
// directory an import path names a package of. The path belongs to the module with the longest
// path that starts it, as Go has it: the importer's own, one that a `replace` with a local path
// leads to, or any other that the workspace holds. A repository rarely holds a module that it
// does not mean, so a `require` of a published version of one is read as the one here.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_GO_MODULES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_GO_MODULES_HPP

#include "engine/core/error.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// `replace old => ./dir`, or => another module.
struct GoReplace {
    std::string path; // old
    /// Workspace-relative; nullopt: not in the workspace.
    std::optional<std::string> dir;

    bool operator==(const GoReplace&) const = default;
};

class GoModules {
public:
    /// go.mod, go.work.
    static bool is_config(std::string_view path) noexcept;

    /// Replaces the document at `path`; false when nothing read here changed (a version). A
    /// go.mod that names no module is dropped, and fails with ConfigError.
    core::Result<bool> set(std::string_view path, std::string_view content);
    void remove(std::string_view path);

    /// The directory of the package that `spec` names in `importer`. nullopt: outside of the
    /// workspace, or in one of several modules of one path that no go.work tells apart.
    std::optional<std::string> package_dir(std::string_view importer, std::string_view spec) const;

private:
    struct Module {
        std::string path;
        std::vector<GoReplace> replaces;

        bool operator==(const Module&) const = default;
    };

    struct Work {
        std::vector<std::string> uses; // the directories of its modules
        std::vector<GoReplace> replaces;

        bool operator==(const Work&) const = default;
    };

    /// Of the modules called `path`, the one of this name that an importer under `work` means.
    std::optional<std::string_view> module_dir(std::string_view path, const Work* work) const;

    std::map<std::string, Module, std::less<>> modules_; // by directory
    std::map<std::string, Work, std::less<>> works_;     // by directory
    /// Module path -> the directories of the modules called that.
    std::map<std::string, std::vector<std::string>, std::less<>> by_path_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_GO_MODULES_HPP
