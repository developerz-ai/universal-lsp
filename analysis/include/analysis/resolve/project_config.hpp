// Build-system files that steer import resolution, read as data: tsconfig.json
// (`baseUrl`, `paths`, `customConditions`, `extends`, `files`, `include`, `exclude`), package.json
// (`name`, `type`, `exports`, `imports`, `main`), composer.json (PSR-4 `autoload`) and
// compile_commands.json (include directories).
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
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct yyjson_val;

namespace ulsp::analysis::resolve {

/// `"@app/*": ["src/app/*"]`: a pattern, and where to look, each as ImportRules::place reads it.
using PathMapping = std::pair<std::string, std::vector<std::string>>;

inline constexpr std::string_view kJsConfig = "jsconfig.json";

struct TsConfig {
    std::string dir;
    /// `baseUrl`, workspace-relative; nullopt when unset or outside of the workspace.
    std::optional<std::string> base_url;
    bool has_base_url = false;
    std::vector<PathMapping> paths;
    /// An empty one is said too: then nothing of the tsconfig that this one extends counts.
    bool has_paths = false;
    /// `customConditions`, sorted: those of a package's `exports` that this project has met.
    std::vector<std::string> conditions;
    bool has_conditions = false;
    /// `extends`, workspace-relative; empty when none, outside the workspace or of a file by
    /// another name, `../tsconfig.base.json`, which is not read.
    std::string extends;
    /// `files`, `include` and `exclude`, workspace-relative and without what is outside of it;
    /// nullopt where the file does not say it. The last two are patterns, `src/**/*.ts`.
    std::optional<std::vector<std::string>> files;
    std::optional<std::vector<std::string>> include;
    std::optional<std::vector<std::string>> exclude;
    /// The directories that a project without an `exclude` leaves out: `outDir` and
    /// `declarationDir`, one each; none where it is `null` or outside of the workspace.
    std::optional<std::vector<std::string>> out_dir;
    std::optional<std::vector<std::string>> declaration_dir;
    /// Whether `moduleResolution` is one of Node's own, by which a path is taken as written, and
    /// whether `module` is, which counts where no config of the chain has the other.
    std::optional<bool> whole_paths;
    std::optional<bool> whole_by_module;

    bool operator==(const TsConfig&) const = default;
};

/// What the tsconfig of a file says of its imports, with `extends` applied. Views into the
/// ProjectConfig, for each import asks and there may be hundreds of paths.
struct ImportRules {
    /// Workspace-relative; nullopt when unset or outside of the workspace.
    std::optional<std::string_view> base_url;
    std::span<const PathMapping> paths;
    /// What `paths` are relative to, as for TypeScript: `baseUrl` if a config of the chain has one,
    /// else the directory of the config that has them. nullopt: it is outside of the workspace.
    std::optional<std::string_view> paths_from;
    std::span<const std::string> conditions;

    /// Where a target of `paths` leads, workspace-relative, with the `/` at its end if it has one;
    /// nullopt: out of the workspace.
    std::optional<std::string> place(std::string_view target) const;
};

/// A value of a package.json's `exports` or `imports`, as it stands in the file.
struct PackageValue {
    enum class Kind : std::uint8_t {
        file,
        null,
        conditions, // `{"@acme/source": "./src/index.ts", "import": "./dist/index.js"}`
        list,       // the first entry that leads to a file
        unread,     // nested too deep: a file, a `null` or neither
    };

    Kind kind = Kind::null;
    /// The one it is under, of the `conditions` that it is in.
    std::string condition;
    /// Of a `file`: workspace-relative; empty when `external`.
    std::string path;
    /// Another package, which only a name of `imports` may stand for.
    bool external = false;
    /// In a PackageName, the values from the one behind it up to here are in it.
    std::size_t end = 0;

    bool operator==(const PackageValue&) const = default;
};

/// A name of a package, with at most one `*`, and what it stands for: the value of it, behind that
/// all that is in it, in the order of the file. One of them at least is a file. `choices` says
/// which to try first.
struct PackageName {
    std::string name;
    std::vector<PackageValue> values;

    bool operator==(const PackageName&) const = default;
};

/// A file that a name may stand for, and how many of the conditions around it the importing project
/// does not name (`browser`), of those that neither Node nor TypeScript knows by itself.
struct Choice {
    const PackageValue* file;
    std::ptrdiff_t unmet;
};

/// The files of `name` in the order in which a project of these `conditions` tries them. First
/// those that it takes with some set of the conditions nobody knows (`import`, `types`). Then
/// guesses, for a checkout that has none of them: those under conditions of its own that it does
/// not name, the fewest unmet first, but none behind a file that is taken without them. They point
/// into `name`.
std::vector<Choice> choices(const PackageName& name, std::span<const std::string> conditions);

struct PackageJson {
    std::string dir;
    std::string name;
    /// `exports`: "." or "./sub", the most specific first.
    std::vector<PackageName> exports;
    /// `imports`, what the package's own files call `#sub`, the most specific first.
    std::vector<PackageName> imports;
    /// `main` / `module` / `types`, first present, workspace-relative.
    std::string main;
    /// `"type": "module"`: Node reads its `.js` files as modules, whose paths have their ending.
    bool modules = false;
    /// Names of `exports` and `imports` that stand for no file: `"./internal/*": null`.
    std::vector<std::string> closed;

    bool operator==(const PackageJson&) const = default;
};

/// A composer.json PSR-4 rule: classes under `prefix` (`Acme\` as PHP spells it, with its
/// trailing backslash) live under `dir`, workspace-relative.
struct Psr4 {
    std::string prefix;
    std::string dir;

    bool operator==(const Psr4&) const = default;
};

/// Include directories: `-iquote`'s, in which a compiler looks for `"till.h"` alone, `-I`'s and
/// `-isystem`'s. One outside of the workspace keeps its place among them (is_outside): nothing in
/// it is indexed, and a header there comes before that of a directory behind it.
struct IncludeDirs {
    std::vector<std::string> all;
    /// Those for `<till.h>`, where that is not all of them.
    std::optional<std::vector<std::string>> angled;

    bool operator==(const IncludeDirs&) const = default;
};

/// One compile_commands.json: file -> its include directories, in the order a compiler
/// looks in them, and every entry's, each once.
struct CompileDb {
    std::map<std::string, IncludeDirs, std::less<>> by_file;
    IncludeDirs all;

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
    /// Register a local config for a move layout. Only canonical filenames select projects.
    /// `extends` is the exact workspace-relative parent, or empty. As in set(), a successful
    /// false value means the effective document did not change.
    core::Result<bool> set_ts_document(std::string_view path, std::string_view content,
                                       std::string extends);
    void remove(std::string_view path);
    /// Has the include directories of each file under the path that `now` gives it.
    void move_compiled(const std::function<std::string(std::string_view path)>& now);

    /// Of the tsconfig governing `file`: config_of().
    ImportRules import_rules_for(std::string_view file) const;
    /// Whether the TypeScript project of `file` takes `other` too: the nearest tsconfig above it
    /// that takes the file itself. Of two files that no tsconfig is above: they are of one package.
    bool one_project(std::string_view file, std::string_view other) const;
    /// Whether TypeScript has the path of a module written with its ending in `file`, as Node has.
    bool takes_whole_paths(std::string_view file) const;
    const PackageJson* package_named(std::string_view name) const;
    /// The nearest package.json above `file`, whose `imports` it may name.
    const PackageJson* package_around(std::string_view file) const;
    /// The PSR-4 rules (`autoload` and `autoload-dev`) of the composer.json
    /// nearest above `file`, longest prefix first; empty when there is none.
    const std::vector<Psr4>& psr4_for(std::string_view file) const;
    /// Include directories for `file`: its own compile entry, else every
    /// entry's (a header has no entry of its own). The first `max_include_dirs`:
    /// every one is tried for every include that names no file otherwise.
    /// `angled`: of `<till.h>`, for which no compiler looks in those of `-iquote`.
    const std::vector<std::string>& include_dirs_for(std::string_view file,
                                                     bool angled = false) const;

    /// Whether one of those is not in the workspace: it is absolute, and the others never are.
    static bool is_outside(std::string_view dir) noexcept { return dir.starts_with('/'); }

    /// Whether none that is in the workspace is known for `file`.
    bool lacks_include_dirs(std::string_view file) const;

    /// Whether a compile command of its own says all of them.
    bool compiled(std::string_view file) const { return own_include_dirs(file) != nullptr; }

    static constexpr std::size_t max_include_dirs = 1024;

private:
    core::Result<bool> set_document(std::string_view path, std::string_view content,
                                    std::optional<std::string> extends);
    std::map<std::string, TsConfig, std::less<>> inherited_;

    /// The configs of one directory. As for TypeScript, jsconfig.json counts where there is no
    /// tsconfig.json; `extends` names either.
    struct TsConfigs {
        std::optional<TsConfig> ts;
        std::optional<TsConfig> js;
    };

    /// The one that counts in `dir`, and the one that `config` extends; null: none (both in
    /// tsconfig_files.cpp).
    const TsConfig* config_in(std::string_view dir) const;
    const TsConfig* extended_by(const TsConfig& config) const;
    /// The one that counts for `file`: that of project_of().
    const TsConfig* config_of(std::string_view file) const;
    /// Whether the tsconfig in `dir` takes `file`.
    bool takes(std::string_view dir, std::string_view file) const;
    /// The directory of the tsconfig that `file` is of, else of the nearest; nullopt: none.
    std::optional<std::string_view> project_of(std::string_view file) const;
    std::string relativize(std::string_view dir, std::string_view path) const;
    /// `path` (relative to `dir`, or absolute) as a workspace-relative
    /// directory; nullopt outside the workspace, "" for its root.
    std::optional<std::string> workspace_dir(std::string_view dir, std::string_view path) const;
    CompileDb read_compile_db(std::string_view dir, yyjson_val* root) const;
    const IncludeDirs* own_include_dirs(std::string_view file) const;
    void merge_include_dirs();

    std::string root_;
    std::map<std::string, TsConfigs, std::less<>> tsconfigs_; // by directory, none without one
    std::map<std::string, PackageJson, std::less<>> packages_;
    std::map<std::string, CompileDb, std::less<>> compile_dbs_;
    IncludeDirs all_include_dirs_; // of every compile_dbs_, each once
    std::map<std::string, std::vector<Psr4>, std::less<>> composer_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_PROJECT_CONFIG_HPP
