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
#include "engine/workspace/gitignore.hpp"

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

    /// `source` names the text in errors.
    static Config parse(std::string_view toml, std::string_view source, std::string root_prefix,
                        std::string_view gitattributes = {});

    /// Built-in defaults, then `.gitattributes` vendored/generated, then
    /// `[index] exclude`; gitignore semantics (last match wins, `!`
    /// re-includes). nullopt: no opinion — git's rules decide.
    std::optional<bool> excluded(std::string_view path, bool is_dir) const {
        return excludes_.match(path, is_dir);
    }

    /// The one ignore verdict for an entry whose parent directory is not
    /// ignored: this config's opinion first, else git's (`layer`, may be null).
    bool ignores(const IgnoreLayer* layer, std::string_view path, bool is_dir) const {
        if (const auto v = excluded(path, is_dir)) {
            return *v;
        }
        return layer != nullptr && layer->verdict(path, is_dir).value_or(false);
    }

    /// `[index] include` (when set) covers it, and its extension is in
    /// `[index] extensions` (when set).
    bool wants_file(std::string_view path) const;

    /// `[index] deprioritize` covers it: background priority even when changed.
    bool deprioritized(std::string_view path) const;

    /// The `[languages]` override for `path`, or "" (the plugin registry decides).
    std::string_view language(std::string_view path) const;

    const DebounceConfig& debounce() const noexcept { return debounce_; }

    /// `[layers.*]` in file order.
    const std::vector<Layer>& layers() const noexcept { return layers_; }

    /// The first declared layer covering `path` — WORKSPACE-relative, unlike
    /// the other path arguments: layers classify indexed files. Null: none.
    const Layer* layer_of(std::string_view path) const;

private:
    IgnoreRules excludes_;
    std::vector<PathPattern> include_;
    std::vector<std::string> extensions_;
    std::vector<PathPattern> deprioritize_;
    std::vector<std::pair<PathPattern, std::string>> languages_;
    DebounceConfig debounce_;
    std::vector<Layer> layers_;
    std::string root_prefix_;
};

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_CONFIG_HPP
