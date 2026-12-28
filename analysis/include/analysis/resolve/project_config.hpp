// Build-system files that steer import resolution, read as data: tsconfig.json
// (`baseUrl`, `paths`, `customConditions`, `extends`), package.json (`name`, `exports`,
// `imports`, `main`), composer.json (PSR-4 `autoload`) and compile_commands.json (include
// directories).
// Never a compiler or a package manager invocation — the doctrine is no external
// processes (docs/spec.md).
//
// All stored paths are workspace-relative. A document that does not parse is
// reported to the caller and ignored; it is the user's project, not our config.
#ifndef ULSP_ANALYSIS_RESOLVE_PROJECT_CONFIG_HPP
#define ULSP_ANALYSIS_RESOLVE_PROJECT_CONFIG_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct yyjson_val;

namespace ulsp::analysis::resolve {

struct TsConfig {
    /// `baseUrl`, workspace-relative; empty when unset (then `paths` are
    /// relative to the tsconfig's directory).
    std::string base_url;
    bool has_base_url = false;
    /// `"@app/*": ["src/app/*"]`, targets already workspace-relative.
    std::vector<std::pair<std::string, std::vector<std::string>>> paths;
    /// An empty one is said too: then nothing of the tsconfig that this one extends counts.
    bool has_paths = false;
    /// `customConditions`: the conditions of a package's `exports` that this project has met.
    std::vector<std::string> conditions;
    bool has_conditions = false;
    /// `extends`, workspace-relative; empty when none or outside the workspace.
    std::string extends;

    bool operator==(const TsConfig&) const = default;
};

/// A file that a name of a package may stand for: which of them is meant, the conditions around
/// it say (`"exports": {".": {"@acme/source": "./src/index.ts", "import": "./dist/index.js"}}`).
struct PackageTarget {
    /// The conditions, as below, around a `null`: where they are met, the search ends there.
    struct Null {
        std::vector<std::string> conditions;
        std::uint8_t unknown = 0;

        bool operator==(const Null&) const = default;
    };

    /// Workspace-relative; empty when `external`.
    std::string path;
    /// The conditions around it that neither Node nor TypeScript knows by itself (`@acme/source`,
    /// `browser`), the outermost first. It is meant where every one of them is met.
    std::vector<std::string> conditions;
    /// Those around it that Node or TypeScript knows (`import`), a bit each, and `default` left
    /// out: whether they are met is not known here.
    std::uint8_t unknown = 0;
    /// Those before it, but for the ones of other entries of a list: `{"browser": null, "import":
    /// "./index.js"}` leads to no file where `browser` is met.
    std::vector<Null> unless;
    /// The smaller, the more likely it is that a tree of sources has its file, as far as `unknown`
    /// says.
    std::string rank;
    /// Another package, which only a name of `imports` may stand for.
    bool external = false;

    bool operator==(const PackageTarget&) const = default;
};

/// A name of a package, with at most one `*`, and its targets, one at least, in the order of the
/// file and without those that are never taken: `choices` says which to try first.
struct PackageName {
    std::string name;
    std::vector<PackageTarget> targets;

    bool operator==(const PackageName&) const = default;
};

/// A target of a name, and how many of its conditions the importing project does not name.
struct Choice {
    const PackageTarget* target;
    std::ptrdiff_t unmet;
};

/// The targets of `name`, never none, in the order in which a file of `project` tries them. First
/// those whose own conditions its tsconfig names, but of these the ones that are never taken there,
/// for another or a `null` before them always is, go last; then the others (`browser`, a
/// bundler's), the fewest unmet first. They point into `name`.
std::vector<Choice> choices(const PackageName& name, const TsConfig& project);

struct PackageJson {
    std::string dir;
    std::string name;
    /// `exports`: "." or "./sub", the most specific first.
    std::vector<PackageName> exports;
    /// `imports`, what the package's own files call `#sub`, the most specific first.
    std::vector<PackageName> imports;
    /// `main` / `module` / `types`, first present, workspace-relative.
    std::string main;

    bool operator==(const PackageJson&) const = default;
};

/// A composer.json PSR-4 rule: classes under `prefix` (`Acme\` as PHP spells it, with its
/// trailing backslash) live under `dir`, workspace-relative.
struct Psr4 {
    std::string prefix;
    std::string dir;

    bool operator==(const Psr4&) const = default;
};

/// One compile_commands.json: file -> its include directories, in its command's
/// order, and every entry's, each once.
struct CompileDb {
    std::map<std::string, std::vector<std::string>, std::less<>> by_file;
    std::vector<std::string> all;

    bool operator==(const CompileDb&) const = default;
};

class ProjectConfig {
public:
    /// `root` is the workspace's absolute path, used to relativize the
    /// absolute paths compile_commands.json is full of.
    explicit ProjectConfig(std::string root) : root_(std::move(root)) {}

    /// True for the base names this class reads.
    static bool is_config(std::string_view path) noexcept;

    /// Replaces the document at `path`; false when it says what the previous version did, of
    /// all that is kept here. So whatever else is read of one is a field of its struct, which
    /// `==` compares, or an edit of it is taken for none. Fails with a ConfigError naming the
    /// file when it does not parse; the previous version is dropped either way.
    core::Result<bool> set(std::string_view path, std::string_view content);
    void remove(std::string_view path);

    /// The tsconfig governing `file`: the nearest one in an ancestor directory,
    /// with `extends` applied.
    TsConfig tsconfig_for(std::string_view file) const;
    const PackageJson* package_named(std::string_view name) const;
    /// The nearest package.json above `file`, whose `imports` it may name.
    const PackageJson* package_around(std::string_view file) const;
    /// The PSR-4 rules (`autoload` and `autoload-dev`) of the composer.json
    /// nearest above `file`, longest prefix first; empty when there is none.
    const std::vector<Psr4>& psr4_for(std::string_view file) const;
    /// Include directories for `file`: its own compile entry, else every
    /// entry's (a header has no entry of its own). The first `max_include_dirs`:
    /// every one is tried for every include that names no file otherwise.
    const std::vector<std::string>& include_dirs_for(std::string_view file) const;

    static constexpr std::size_t max_include_dirs = 1024;

private:
    std::string relativize(std::string_view dir, std::string_view path) const;
    /// `path` (relative to `dir`, or absolute) as a workspace-relative
    /// directory; nullopt outside the workspace, "" for its root.
    std::optional<std::string> workspace_dir(std::string_view dir, std::string_view path) const;
    CompileDb read_compile_db(std::string_view dir, yyjson_val* root) const;
    void merge_include_dirs();

    std::string root_;
    std::map<std::string, TsConfig, std::less<>> tsconfigs_;
    std::map<std::string, PackageJson, std::less<>> packages_;
    std::map<std::string, CompileDb, std::less<>> compile_dbs_;
    std::vector<std::string> all_include_dirs_; // of every compile_dbs_, each once
    std::map<std::string, std::vector<Psr4>, std::less<>> composer_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_PROJECT_CONFIG_HPP
