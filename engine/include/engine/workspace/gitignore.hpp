// gitignore(5), natively — no `git` process (ADR 0003, scripts/lint/no-subprocess.ts).
//
// Every path here is relative to the GIT ROOT ("src/a.c", no leading slash),
// which is what anchored patterns are anchored to. Sources, lowest precedence
// first: `core.excludesFile`, `$GIT_COMMON_DIR/info/exclude`, then each
// directory's `.gitignore`, deeper beating shallower. Within one source the
// last matching line wins.
//
// "A file cannot be re-included when a parent directory is excluded" is the
// walk's job (it never descends an ignored directory) and `IgnoreLayer::ignored_path`'s
// (it checks ancestors first).
//
// Not supported, by decision: `core.ignoreCase` (matching is case-sensitive),
// `[include]` in git config files.
#ifndef ULSP_ENGINE_WORKSPACE_GITIGNORE_HPP
#define ULSP_ENGINE_WORKSPACE_GITIGNORE_HPP

#include "engine/workspace/worktree.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::workspace {

/// git's wildmatch with WM_PATHNAME: `*`, `?` and `[...]` never match '/';
/// `**` between slashes (or at either end) matches across directories.
bool wildmatch(std::string_view pattern, std::string_view text);

/// One gitignore line, compiled. Paths are git-root-relative, no trailing '/'.
class PathPattern {
public:
    /// nullopt for a blank line or a comment. `base` is the directory the
    /// pattern is relative to, with a trailing '/' ("" for the git root).
    static std::optional<PathPattern> parse(std::string_view line, std::string_view base);

    /// Whether the glob matches; `negated()` says what a match means.
    bool matches(std::string_view path, bool is_dir) const;

    /// `path` or any of its parent directories matches — "src/" covers src/a/b.c.
    bool covers(std::string_view path) const;

    bool negated() const noexcept { return negated_; }

private:
    /// What is left to decide once `head_` and `tail_` fit.
    enum class Rest : std::uint8_t {
        literal, // the glob is all head: the text is it, or longer
        star,    // one leading '*', then all tail: no '/' before the tail
        glob,    // anything else: wildmatch
    };

    std::string base_;
    std::string glob_;
    /// Literal bytes every match starts / ends with. Nearly every pattern of a
    /// real .gitignore fails on one of them, without a walk over the glob.
    std::string head_;
    std::string tail_;
    Rest rest_ = Rest::glob;
    bool negated_ = false;
    bool dir_only_ = false;
    bool anchored_ = false; // contained '/': matched against the path below base
};

/// One ignore source: the patterns of one file. Never fails to build: git
/// ignores what it cannot parse, and so do we (an unterminated `[` matches nothing).
class IgnoreRules {
public:
    IgnoreRules() = default;

    static IgnoreRules parse(std::string_view text, std::string_view base);

    void add(PathPattern pattern) { patterns_.push_back(std::move(pattern)); }

    /// nullopt: no pattern matched. true: ignored. false: re-included by `!`.
    /// The last matching pattern wins.
    std::optional<bool> match(std::string_view path, bool is_dir) const;

    bool empty() const noexcept { return patterns_.empty(); }

private:
    std::vector<PathPattern> patterns_;
};

/// A stack of sources: this directory's rules over its parent's. Layers are
/// immutable once built; whoever builds them owns them and outlives every child.
struct IgnoreLayer {
    const IgnoreLayer* parent = nullptr;
    IgnoreRules rules;

    /// The verdict for an entry whose parent directories are all known not
    /// ignored (the walk's case). nullopt when no layer has an opinion.
    std::optional<bool> verdict(std::string_view path, bool is_dir) const;

    /// The full answer for an arbitrary path: any ignored ancestor directory
    /// ignores it. `this` must be the layer in effect for `path`'s directory.
    bool ignored_path(std::string_view path, bool is_dir) const;
};

/// Owns layers (stable addresses for its lifetime) and maps each walked
/// directory to the layer in effect there.
class IgnoreTree {
public:
    const IgnoreLayer* adopt(std::unique_ptr<IgnoreLayer> layer);

    /// `dir` is git-root-relative with a trailing '/' ("" for the git root).
    void set_dir(std::string dir, const IgnoreLayer* layer);

    /// nullptr when `dir` was never walked (it is ignored, or not yet seen).
    const IgnoreLayer* layer_for_dir(std::string_view dir) const;

private:
    std::vector<std::unique_ptr<IgnoreLayer>> layers_;
    std::unordered_map<std::string, const IgnoreLayer*> dirs_;
};

/// HOME and XDG_CONFIG_HOME, injected so tests never read the real ones.
struct GitEnv {
    std::filesystem::path home;
    std::filesystem::path xdg_config_home; // empty: $HOME/.config

    static GitEnv from_environment();
};

/// The last `section.key` value in git-config text, or nullopt. Section and key
/// names are case-insensitive; values are unquoted and unescaped as git does.
std::optional<std::string> git_config_value(std::string_view text, std::string_view section,
                                            std::string_view key);

/// The two sources below every `.gitignore`: `core.excludesFile` (from
/// $XDG_CONFIG_HOME/git/config, ~/.gitconfig, then the repo's config — last
/// wins; default $XDG_CONFIG_HOME/git/ignore) and `info/exclude`. Returns the
/// top layer (info/exclude over excludesFile), owned by `tree`. Missing files
/// are empty layers.
const IgnoreLayer* load_base_layers(IgnoreTree& tree, const GitLayout& layout, const GitEnv& env);

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_GITIGNORE_HPP
