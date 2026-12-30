// Project configuration: `ulsp.toml` at the workspace root, or
// `.ulsp/config.toml` (local, never committed). Schema: docs/engine/config.md.
//
// Invalid config THROWS `ConfigError` naming the file, line, key and fix —
// an unknown key, a wrong type, an out-of-range number. Unlike tools that warn
// and skip, a typo here never silently means "index everything".
//
// Every path argument is git-root-relative, like the ignore rules
// (workspace/gitignore.hpp); patterns are anchored at the workspace root.
#ifndef ULSP_ENGINE_WORKSPACE_CONFIG_HPP
#define ULSP_ENGINE_WORKSPACE_CONFIG_HPP

#include "engine/watch/debounce.hpp"
#include "engine/workspace/git_index.hpp"
#include "engine/workspace/gitignore.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::workspace {

using watch::DebounceConfig;

/// One `[layers.<name>]` table: the files it holds and the layers they may
/// depend on. A dependency from a file in one layer to a file in another
/// layer not listed in `may_use` is a violation (`ulsp check-layers`).
struct Layer {
    std::string name;
    /// Gitignore patterns anchored at the workspace root.
    std::vector<PathPattern> paths;
    std::vector<std::string> may_use;
};

/// One entry of `[affected] outside`, with what an error says of it.
struct OutsidePattern {
    PathPattern pattern;
    std::string text;
    std::string where; // `/repo/ulsp.toml:12`
};

/// What the index does with an entry of a directory it enters.
enum class Verdict : std::uint8_t {
    take,
    /// A directory git ignores that holds files it tracks all the same: only those.
    take_tracked,
    /// git ignores it, `ulsp.toml` excludes it, or it is never source.
    ignored,
    /// Left out by ulsp's own judgement — its name, or `.gitattributes` — and so
    /// reported (workspace/left_out.hpp).
    left_out,
};

/// Which of the rules in Config::decide spoke, the first with an opinion.
enum class DecidedBy : std::uint8_t {
    nothing, // it is taken for want of any
    config,  // `[index] exclude`
    never_source,
    attributes, // `.gitattributes`
    name,       // the directory's
    git,
};

struct Decision {
    Verdict verdict = Verdict::take;
    DecidedBy by = DecidedBy::nothing;
};

/// What left an entry out, and the `index.exclude` entry that brings it back.
struct LeftOutRule {
    /// The `.gitattributes` pattern; "" when it was the directory's name.
    std::string attribute;
    std::string bring_back;
};

/// The files a configuration is made of, as they were read.
struct ConfigText {
    std::optional<std::string> top;   // `ulsp.toml`
    std::optional<std::string> local; // `.ulsp/config.toml`
    std::string attributes;           // `.gitattributes`, "" for none

    static ConfigText read(const std::filesystem::path& workspace_root);

    friend bool operator==(const ConfigText&, const ConfigText&) = default;
};

class Config {
public:
    /// Built-in defaults, then what `gitattributes` (`.gitattributes` text)
    /// marks linguist-vendored / linguist-generated; patterns anchored at
    /// `root_prefix` (the workspace root relative to the git root, trailing
    /// '/', "" when they coincide).
    explicit Config(std::string root_prefix = {}, std::string_view gitattributes = {});

    /// Reads `ulsp.toml` or `.ulsp/config.toml` and `.gitattributes` under
    /// `workspace_root`; defaults when none exists; `ConfigError` when both
    /// config files do.
    static Config load(const std::filesystem::path& workspace_root, std::string root_prefix);

    /// The same of files already read.
    static Config of(const ConfigText& text, const std::filesystem::path& workspace_root,
                     std::string root_prefix);

    /// `source` names the text in errors.
    static Config parse(std::string_view toml, std::string_view source, std::string root_prefix,
                        std::string_view gitattributes = {});

    /// The one verdict on an entry whose parent directory is entered. The first with
    /// an opinion decides: `[index] exclude` (last match wins, `!` re-includes); what is
    /// never source; `.gitattributes`; the directory's name, against what git tracks;
    /// git's ignore rules (`layer`, may be null), which never hide a tracked file.
    Decision decide(const IgnoreLayer* layer, const TrackedFiles& tracked, std::string_view path,
                    bool is_dir) const;

    Verdict verdict(const IgnoreLayer* layer, const TrackedFiles& tracked, std::string_view path,
                    bool is_dir) const {
        return decide(layer, tracked, path, is_dir).verdict;
    }

    /// Whether the verdict on a directory above `path` may turn on how much git tracks in
    /// it, and not only on whether it tracks anything.
    bool below_a_copy(std::string_view path) const;

    /// Why the last of these verdicts was `left_out`. `path` is one that was.
    LeftOutRule left_out_rule(std::string_view path, bool is_dir) const;

    /// `[index] include` (when set) covers it, and its extension is in
    /// `[index] extensions` (when set).
    bool wants_file(std::string_view path) const;

    /// `[index] rank_lower` covers it: indexed like the rest, and after it in what a search
    /// finds. `path` is WORKSPACE-relative, as layer_of's.
    bool ranks_lower(std::string_view path) const;

    bool ranks_any_lower() const noexcept { return !rank_lower_.empty(); }

    /// The `[languages]` override for `path`, or "" (the plugin registry decides).
    std::string_view language(std::string_view path) const;

    const DebounceConfig& debounce() const noexcept { return debounce_; }

    /// `[layers.*]` in file order.
    const std::vector<Layer>& layers() const noexcept { return layers_; }

    /// The first declared layer covering `path` — WORKSPACE-relative, unlike
    /// the other path arguments: layers classify indexed files. Null: none.
    const Layer* layer_of(std::string_view path) const;

    /// `[affected] outside`: the tests that start the program from outside, WORKSPACE-relative
    /// as layers are. nullopt: nobody said which. Empty: none does.
    const std::optional<std::vector<OutsidePattern>>& outside() const noexcept { return outside_; }

private:
    /// A `.gitattributes` line that speaks of vendored or generated files.
    struct Declared {
        PathPattern pattern;
        std::string text;
    };

    const Declared* declared(std::string_view path, bool is_dir) const;
    /// `[index] exclude` re-includes a directory above `path`.
    bool brought_back(std::string_view path) const;
    /// The directory's name says it is not the user's code, and git does not say otherwise.
    bool named_as_other(const TrackedFiles& tracked, std::string_view path) const;

    IgnoreRules exclude_; // `[index] exclude`
    IgnoreRules never_;
    IgnoreRules tools_;
    IgnoreRules guesses_;
    IgnoreRules copies_;
    std::vector<Declared> declared_;
    std::vector<PathPattern> include_;
    std::vector<std::string> extensions_;
    std::vector<PathPattern> rank_lower_;
    std::vector<std::pair<PathPattern, std::string>> languages_;
    DebounceConfig debounce_;
    std::vector<Layer> layers_;
    std::optional<std::vector<OutsidePattern>> outside_;
    std::string root_prefix_;
};

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_CONFIG_HPP
