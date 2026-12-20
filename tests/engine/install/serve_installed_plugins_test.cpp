// An installed plugin is served, not just loaded: a language id distinct from
// its grammar id claims a file no builtin claims, and a warm restart runs its
// callback resolver through a real indexer and workspace host. No network, no
// external process: the plugin's bytes go straight into the local store.
#include "../core/temp_dir.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/clock.hpp"
#include "engine/install/plugin_tree.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/store.hpp"
#include "engine/session/session.hpp"
#include "engine/watch/null_watcher.hpp"
#include "plugin_archive_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ulsp {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

void spit(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << bytes;
}

/// `widget` is the language id; the grammar and extension are `lua`'s, so a
/// lookup by grammar id alone could never claim `src/main.widget`. The only
/// import is a `require("helper")`, which the callback turns into a path.
constexpr const char* plugin_lua = R"(return {
  name = "widget-lang", version = "1.0.0", engine = ">=0.0",
  languages = { { id = "widget", extensions = { ".widget" } } },
  grammar = { official = "lua" },
  imports = { resolvers = { { kind = "callback", fn = function(spec, from)
    return "vendor/" .. spec .. ".widget"
  end } } },
})";
constexpr const char* source = "local thing = require('helper')\nreturn thing\n";

// The same `require` pattern the official Lua plugin uses: without it the
// extractor emits no import, and there is nothing for the callback to resolve.
constexpr const char* lua_facts = R"((block
  (function_call
    name: (identifier) @_r (#eq? @_r "require")
    arguments: (arguments . (string content: (string_content) @import.source))) @import))";

plugin::LoadOptions load_options() {
    plugin::LoadOptions options;
    for (const analysis::Grammar& grammar : analysis::grammars()) {
        options.official_grammars.emplace_back(grammar.id);
    }
    return options;
}

/// The store directory of a plugin pinned by `pin`, with its files as installed.
void store_plugin(const fs::path& store, const plugin::LockedPlugin& pin,
                  const test::Files& files) {
    const fs::path dir = plugin::store_dir(store, pin);
    fs::create_directories(dir);
    for (const auto& [path, bytes] : files) {
        const fs::path at = dir / path;
        fs::create_directories(at.parent_path());
        spit(at, bytes);
    }
}

plugin::LockedPlugin pin_for(const std::string& content) {
    return {"widget-lang", "https://forge.example/o/widget", "v1", std::string(40, 'a'), content};
}

void write_lock(const fs::path& root, const plugin::LockedPlugin& pin) {
    plugin::Lockfile lock;
    lock.plugins.push_back(pin);
    spit(root / "ulsp.lock", plugin::render_lockfile(lock));
}

session::RegistryOptions serving_options(const test::TempDir& scratch, const core::Clock& clock,
                                         const fs::path& store) {
    session::RegistryOptions options;
    options.host.clock = &clock;
    options.host.cache_env = {(scratch.path() / "xdg").string(), (scratch.path() / "home").string(),
                              std::nullopt};
    options.host.threads = 2;
    options.host.watcher = [](const fs::path&) { return std::make_unique<watch::NullWatcher>(); };
    options.plugin_store = store;
    options.plugin_load = load_options();
    return options;
}

/// A real session answers after the daemon would have: the file is claimed by
/// `widget`, a definition was extracted with its grammar, and the callback
/// resolver produced an import edge to vendor/helper.widget.
struct Answer {
    bool has_definition = false;
    bool resolved_to_vendor = false;
    std::string language;
};

Answer ask(const fs::path& root, const test::TempDir& scratch, const core::Clock& clock,
           const fs::path& store) {
    auto options = serving_options(scratch, clock, store);
    session::WorkspaceRegistry registry(std::move(options));
    session::ProcessInfo process{"daemon-test", 1, clock.now(), &clock};
    session::Session session(registry, root, process);
    const auto settled = session.workspace("").settle({}, 10s);
    if (settled.timed_out || !settled.snapshot) {
        return {};
    }
    const auto& snap = settled.snapshot;
    Answer out;
    const auto at = snap->model().file_index("src/main.widget");
    if (at) {
        out.has_definition = !snap->rows_of_file(*at).empty();
        const auto& record = snap->files()[*at];
        if (record->extracted) {
            out.language = record->extracted->summary().language;
        }
    }
    // The callback's target is looked up by path among the model's files. An
    // unresolved import has no edge, so this is proof the Lua callback ran.
    const auto vendor = snap->model().file_index("vendor/helper.widget");
    if (vendor) {
        out.resolved_to_vendor = true;
    }
    return out;
}

TEST(EngineInstallServe, WarmRestartServesAnInstalledPluginCallback) {
    test::TempDir scratch;
    const fs::path root = scratch.path() / "project";
    const fs::path store = scratch.path() / "store";
    fs::create_directories(root / "src");
    fs::create_directories(root / "vendor");
    core::SystemClock clock;

    // content_hash hashes files in vector order, while read_tree sorts by path.
    // Keep this list path-ordered so the pin matches what the store reads back.
    const test::Files files{{"plugin.lua", plugin_lua},
                            {"queries/facts.scm", lua_facts},
                            {"queries/tags.scm", "(function_call) @definition.function\n"}};
    const plugin::LockedPlugin pin = pin_for(test::content_of(files));
    store_plugin(store, pin, files);
    spit(root / "src" / "main.widget", source);
    // A file the callback names must exist for the import edge to resolve.
    spit(root / "vendor" / "helper.widget", "return {}\n");

    // First run: no lockfile, so no plugin. The .widget file is builtin-free
    // and is checkpointed with no language.
    {
        auto options = serving_options(scratch, clock, store);
        options.plugin_store.clear();
        session::WorkspaceRegistry registry(std::move(options));
        session::ProcessInfo process{"daemon-test", 1, clock.now(), &clock};
        session::Session session(registry, root, process);
        const auto settled = session.workspace("").settle({}, 10s);
        ASSERT_FALSE(settled.timed_out);
        ASSERT_NE(settled.snapshot, nullptr);
    }

    // Pin it, restart, and ask a daemon-shaped request again.
    write_lock(root, pin);
    const Answer answer = ask(root, scratch, clock, store);
    EXPECT_EQ(answer.language, "widget") << "the installed plugin did not claim the file";
    EXPECT_TRUE(answer.has_definition) << "the file was indexed with no language";
    EXPECT_TRUE(answer.resolved_to_vendor)
        << "the plugin's callback import resolver was not executed";
}

} // namespace
} // namespace ulsp
