// A plugin is a directory with `plugin.lua` at its root, returning one table:
// identity (name, version, minimum engine), the languages it serves, its
// grammar, its queries, and the tier tables compiled by compile_rules.hpp.
// Schema: docs/plugins/schema.md (generated from schema.cpp).
//
// Loading is fail-fast: anything wrong throws `PluginError` naming the file, the
// key as plugin.lua spells it, and the fix. `ulsp plugin check` runs the same
// load (registry.hpp `check_plugin_dir`).
#ifndef ULSP_ENGINE_PLUGIN_MANIFEST_HPP
#define ULSP_ENGINE_PLUGIN_MANIFEST_HPP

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
#include <variant>
#include <vector>

namespace ulsp::plugin {

enum class QueryKind : std::uint8_t {
    tags,
    locals,
    highlights,
    folds,
    outline,
    injections,
    textobjects,
    facts
};

/// Spelled as plugin.lua's `queries` keys, in `QueryKind` order.
inline constexpr std::array<std::string_view, 8> query_kind_names{
    "tags", "locals", "highlights", "folds", "outline", "injections", "textobjects", "facts"};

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

/// A grammar compiled into the engine, by id.
struct OfficialGrammar {
    std::string id;
};

/// A plugin-author-built grammar library. Declared and validated; not loadable
/// yet (`open_community_grammar`).
struct CommunityGrammar {
    std::string path; // relative to the plugin dir
    std::string symbol;
    std::uint32_t abi_min = 0;
    std::uint32_t abi_max = 0;
};

using GrammarRef = std::variant<OfficialGrammar, CommunityGrammar>;

struct Manifest {
    std::string name;
    std::string version;
    std::string description;
    std::uint32_t engine_major = 0;
    std::uint32_t engine_minor = 0;
    std::vector<LanguageSpec> languages;
    GrammarRef grammar;
    /// Query text by `QueryKind`, file contents already read; empty: none.
    std::array<std::string, query_kind_names.size()> queries;

    const std::string& query(QueryKind kind) const noexcept {
        return queries[static_cast<std::size_t>(kind)];
    }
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
    std::vector<CallbackPath> callbacks; // CallbackRef::slot indexes this
};

/// The identity/language/grammar/query part of a schema-validated `root`.
/// `source` names plugin.lua in errors; `files` reads query files.
Manifest read_manifest(const Table& root, std::string_view source, const FileReader& files,
                       const LoadOptions& options);

/// Runs plugin.lua in a scratch state, validates it and compiles it.
Plugin load_plugin(std::string origin, const FileReader& files, const LoadOptions& options);

/// `load_plugin` over a directory on disk.
Plugin load_plugin_dir(const std::filesystem::path& dir, const LoadOptions& options);

/// The seam where a community grammar's library will be opened. Until that
/// lands it always throws `PluginError` saying so — never a silent fallback.
[[noreturn]] void open_community_grammar(const CommunityGrammar& grammar, std::string_view source);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_MANIFEST_HPP
