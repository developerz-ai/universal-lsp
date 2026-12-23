// A plugin is a directory with `plugin.lua` at its root, returning one table:
// identity (name, version, the engine it is for), the languages it serves, its
// grammar, its queries, and the tier tables compiled by compile_rules.hpp.
// Schema: docs/plugins/schema.md (generated from schema.cpp).
//
// Loading is fail-fast: anything wrong throws `PluginError` naming the file, the
// key as plugin.lua spells it, and the fix. `ulsp plugin check` runs the same
// load (registry.hpp `check_plugin_dir`).
#ifndef ULSP_ENGINE_PLUGIN_MANIFEST_HPP
#define ULSP_ENGINE_PLUGIN_MANIFEST_HPP

#include "engine/core/error.hpp"
#include "engine/plugin/budget.hpp"
#include "engine/plugin/compile_rules.hpp"
#include "engine/plugin/schema.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::plugin {

enum class QueryKind : std::uint8_t { tags, locals, highlights, folds, outline, injections, facts };

/// Spelled as plugin.lua's `queries` keys, in `QueryKind` order.
inline constexpr std::array<std::string_view, 7> query_kind_names{
    "tags", "locals", "highlights", "folds", "outline", "injections", "facts"};

struct LanguageSpec {
    std::string id;
    std::vector<std::string> extensions; // with the dot
    /// Extensions of another language whose files are this one's when their
    /// text holds one of `content_markers` (content_markers.hpp).
    std::vector<std::string> shared_extensions;
    std::vector<std::string> content_markers;
    std::vector<std::string> filenames;
    std::vector<std::string> shebangs; // interpreter names
    std::vector<std::string> aliases;  // modeline / fence names
};

/// A version of the plugin API, which is the engine's own version. Stable from
/// 1.0: a plugin's `engine = ">=M.N"` accepts minor N and later of major M, and no
/// other major.
struct ApiVersion {
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
};

/// What an engine speaks. A 0.x engine is a preview of the next major and speaks
/// its `.0`: cutting the major then changes no plugin's fate.
ApiVersion plugin_api(std::uint32_t engine_major, std::uint32_t engine_minor);

struct Manifest {
    std::string name;
    std::string version;
    std::string description;
    ApiVersion engine;
    std::vector<LanguageSpec> languages;
    /// The id of a grammar compiled into the engine.
    std::string grammar;
    /// Query text by `QueryKind`, file contents already read; empty: none.
    std::array<std::string, query_kind_names.size()> queries;

    const std::string& query(QueryKind kind) const noexcept {
        return queries[static_cast<std::size_t>(kind)];
    }
};

/// Why an engine that speaks `api` refuses a plugin written for `asked`: the
/// problem and the fix; nullopt when it loads it.
struct EngineRefusal {
    std::string problem;
    std::string fix;
};

std::optional<EngineRefusal> engine_refusal(ApiVersion asked, ApiVersion api);

/// The plugin is for another engine than this one. Nothing else in it was judged: another
/// version may have keys this one has not.
class EngineRefused final : public core::PluginError {
public:
    using core::PluginError::PluginError;
};

struct LoadOptions {
    Budget budget{};
    /// Grammar ids compiled into this binary (analysis::grammars()). A plugin
    /// naming any other official grammar is refused.
    std::vector<std::string> official_grammars;
};

/// Reads a plugin file by path relative to the plugin dir; nullopt when absent.
using FileReader = std::function<std::optional<std::string>(std::string_view relative)>;

/// A loaded plugin: plain data plus plugin.lua's text, which each worker
/// thread runs again to pin the functions at `callbacks` (registry.hpp).
struct Plugin {
    std::string origin; // the plugin dir as given, or "plugins/<dir>" when compiled in
    std::string source; // plugin.lua
    Manifest manifest;
    Rules rules;
    std::vector<std::string_view> provisional; // the `provisional_keys()` it uses
    std::vector<CallbackPath> callbacks;       // CallbackRef::slot indexes this
};

/// The identity/language/grammar/query part of a schema-validated `root`.
/// `source` names plugin.lua in errors; `files` reads query files.
Manifest read_manifest(const Table& root, std::string_view source, const FileReader& files,
                       const LoadOptions& options);

/// Runs plugin.lua in a scratch state, validates it and compiles it.
Plugin load_plugin(std::string origin, const FileReader& files, const LoadOptions& options);

/// `load_plugin` over a directory on disk.
Plugin load_plugin_dir(const std::filesystem::path& dir, const LoadOptions& options);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_MANIFEST_HPP
