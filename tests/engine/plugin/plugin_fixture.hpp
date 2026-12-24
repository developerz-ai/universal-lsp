// Shared helpers for the plugin suites: plugins built from in-memory files, so
// a test states its whole plugin.lua inline and its errors name "mem/plugin.lua".
#ifndef ULSP_TESTS_ENGINE_PLUGIN_PLUGIN_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_PLUGIN_PLUGIN_FIXTURE_HPP

#include "engine/plugin/manifest.hpp"
#include "engine/plugin/registry.hpp"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

/// The grammars the binary ships (analysis::grammars(); engine tests do not link
/// analysis): what every official plugin under plugins/ is loaded against.
inline plugin::LoadOptions options(plugin::Budget budget = {}) {
    return {.budget = budget,
            .official_grammars = {
                "astro",      "bash",       "c",          "clojure", "cmake",  "cpp",  "csharp",
                "css",        "dart",       "dockerfile", "elixir",  "elm",    "erb",  "erlang",
                "gdscript",   "go",         "graphql",    "haskell", "hcl",    "heex", "html",
                "java",       "javascript", "json",       "julia",   "kotlin", "lua",  "luau",
                "make",       "markdown",   "nix",        "objc",    "ocaml",  "perl", "php",
                "powershell", "proto",      "python",     "r",       "ruby",   "rust", "scala",
                "scss",       "solidity",   "sql",        "svelte",  "swift",  "toml", "tsx",
                "typescript", "vue",        "yaml",       "zig"}};
}

/// A valid manifest for `name` serving `.<name>` files, plus `extra` fields.
inline std::string manifest(const std::string& name, const std::string& extra = "") {
    return "return {\n"
           "  name = \"" +
           name +
           "\", version = \"0.1.0\", engine = \">=1.0\",\n"
           "  languages = { { id = \"" +
           name + "\", extensions = { \"." + name +
           "\" } } },\n"
           "  grammar = { official = \"lua\" },\n" +
           extra + "}\n";
}

/// A manifest whose single callback (`imports.resolvers[1].fn`) has `body`.
inline std::string with_callback(const std::string& name, const std::string& body) {
    return manifest(name, "  imports = { resolvers = { { kind = \"callback\", fn = function(spec, "
                          "from)\n" +
                              body + "\nend } } },\n");
}

inline plugin::Plugin from_files(std::map<std::string, std::string, std::less<>> files,
                                 const plugin::LoadOptions& opts = options()) {
    const plugin::FileReader reader =
        [&files](std::string_view relative) -> std::optional<std::string> {
        const auto it = files.find(relative);
        return it == files.end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    return plugin::load_plugin("mem", reader, opts);
}

inline plugin::Plugin from_source(const std::string& lua,
                                  const plugin::LoadOptions& opts = options()) {
    return from_files({{"plugin.lua", lua}}, opts);
}

/// The registry's first plugin's first callback.
inline plugin::CallbackRef first_callback(const plugin::Plugin& p) {
    return p.rules.imports.resolvers.at(0).callback.value();
}

inline plugin::Registry registry_of(std::vector<plugin::Plugin> plugins,
                                    plugin::Budget budget = {}) {
    return plugin::Registry(std::move(plugins), budget);
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_PLUGIN_PLUGIN_FIXTURE_HPP
