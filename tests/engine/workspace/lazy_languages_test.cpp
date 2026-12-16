// An official plugin's Lua runs when its language is first used: all of them used
// to run before the first answer, a third of a warm query
// (docs/engine/performance.md, "Lazy loading"). A process pays for the languages
// whose files it extracts, and one that answers from a cache for none. Each test
// is its own process (ctest runs one test per process), so the load counter starts
// at zero in each.
#include "../core/temp_dir.hpp"
#include "../daemon/repo_fixture.hpp"
#include "../plugin/plugin_fixture.hpp"
#include "analysis/official_languages.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/index/index_stats.hpp"
#include "engine/index/queries.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "engine/plugin/tree.hpp"
#include "engine/session/workspace_host.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/null_watcher.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <latch>
#include <memory>
#include <thread>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

class LazyLanguages : public testing::Test {
protected:
    /// No registry named: the builtin one, on first use.
    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.clock = &clock_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [](const fs::path&) { return std::make_unique<watch::NullWatcher>(); };
        o.host.threads = 2;
        o.host.tick = 5ms;
        return o;
    }

    core::FakeClock clock_;
    test::TempDir scratch_;
};

TEST_F(LazyLanguages, NoPluginLoadsUntilAWorkspaceDoes) {
    const fs::path repo = scratch_.path() / "a";
    test::make_chain_repo(repo, "alpha", 3);
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo);
    EXPECT_EQ(registry.tick(true), 0U);
    session::drop_queries(registry.options().host); // a daemon going to rest
    EXPECT_EQ(plugin::official_plugin_loads(), 0U) << "hosting a cold workspace ran plugin Lua";

    // Preload the shared table as a resident daemon should: the builtin registry
    // is otherwise rebuilt by whichever resolution path reaches it after the
    // registry's holder is gone. Pinning here makes the count measure one load
    // of plugin Lua for the served workspace.
    const auto& builtin = analysis::parse::LanguageRegistry::builtin();
    ASSERT_NE(builtin.find("lua"), nullptr) << "the shared official table was not built";
    const auto answer = lease.host().settle({}, 60s);
    ASSERT_TRUE(answer.snapshot);
    EXPECT_FALSE(indexer::resolve_symbol(*answer.snapshot, "alphaFn2").empty());
    EXPECT_EQ(plugin::official_plugin_loads(), 1U) << "a TypeScript repository needs one plugin";
}

#if !defined(_WIN32)
// The cache is written by a process of its own: in this one the languages would
// be loaded already.
TEST_F(LazyLanguages, AWarmAnswerLoadsNoPlugin) {
    const fs::path repo = scratch_.path() / "a";
    test::make_chain_repo(repo, "alpha", 3);
    const auto settled = [&] {
        session::WorkspaceRegistry registry(options());
        const session::Lease lease = registry.acquire(repo);
        const auto answer = lease.host().settle({}, 60s);
        return answer.snapshot != nullptr &&
               !indexer::resolve_symbol(*answer.snapshot, "alphaFn2").empty();
    };
    EXPECT_EXIT(std::exit(settled() && plugin::official_plugin_loads() == 1U ? 0 : 1),
                testing::ExitedWithCode(0), "");
    EXPECT_TRUE(settled());
    EXPECT_EQ(plugin::official_plugin_loads(), 0U);
}
#endif

TEST_F(LazyLanguages, ARegistryThatIsNamedIsTheOneUsed) {
    const analysis::parse::LanguageRegistry none{std::vector<analysis::parse::LanguageSpec>{}};
    session::HostOptions host = options().host;
    host.registry = &none;
    EXPECT_EQ(&session::languages(host), &none);
    EXPECT_EQ(plugin::official_plugin_loads(), 0U);
}

TEST_F(LazyLanguages, NamingALanguageAndCompilingItsQueriesLoadsNoPlugin) {
    const session::HostOptions host = options().host;
    const auto& languages = session::languages(host);
    EXPECT_EQ(languages.detect("a/Rakefile", {}), languages.find("ruby"));
    EXPECT_EQ(languages.detect("bin/tool", "#!/usr/bin/env python3\n"), languages.find("python"));
    EXPECT_EQ(languages.detect("x.h", "namespace a {\nclass B {};\n}\n"), languages.find("cpp"));
    for (const auto& language : languages.languages()) {
        EXPECT_NE(language->extractor_version(), 0U);
        EXPECT_FALSE(indexer::declared_level(*language).empty());
    }
    EXPECT_GT(languages.find("go")->queries().extraction().pattern_count(), 0U);
    EXPECT_NE(languages.find("go")->highlights(), nullptr);
    EXPECT_EQ(plugin::official_plugin_loads(), 0U);
}

TEST_F(LazyLanguages, ConcurrentFirstUsesShareOneLoad) {
    const session::HostOptions host = options().host;
    constexpr int threads = 8;
    std::latch start(1);
    std::vector<const analysis::parse::LanguageSpec*> seen(threads, nullptr);
    {
        std::vector<std::jthread> pool;
        for (int i = 0; i < threads; ++i) {
            pool.emplace_back([&, i] {
                start.wait();
                seen[static_cast<std::size_t>(i)] =
                    &session::languages(host).find("python")->spec();
                session::drop_queries(host);
            });
        }
        start.count_down();
    }
    ASSERT_NE(seen.front(), nullptr);
    for (const auto* spec : seen) {
        EXPECT_EQ(spec, seen.front());
    }
    EXPECT_EQ(seen.front()->origin, "plugins/python");
    EXPECT_EQ(plugin::official_plugin_loads(), 1U);
}

TEST_F(LazyLanguages, MetadataIsAvailableBeforeRulesAreCompiled) {
    const auto* row = analysis::find_official_row("python");
    ASSERT_NE(row, nullptr);
    const analysis::parse::LanguageRegistry registry(
        std::vector<analysis::parse::LanguageSpec>{analysis::official_language(*row).spec});
    const auto* meta = registry.metadata("python");
    ASSERT_NE(meta, nullptr);
    EXPECT_FALSE(meta->extensions.empty());
    EXPECT_FALSE(meta->tier.empty());
    EXPECT_EQ(registry.find("python"), nullptr) << "metadata loaded rules";
}

TEST_F(LazyLanguages, RulesCompileOnFirstUseAndVersionIsRecorded) {
    const auto& builtin = analysis::parse::LanguageRegistry::builtin();
    const auto* python = builtin.find("python");
    ASSERT_NE(python, nullptr);
    EXPECT_FALSE(python->queries_compiled());
    (void)python->queries();
    EXPECT_TRUE(python->queries_compiled());

    // Each held language records its own extractor hash once rules are compiled.
    EXPECT_NE(builtin.extractor_version("python"), 0U);
    EXPECT_NE(builtin.extractor_version("python"), builtin.extractor_version("go"));
}

TEST_F(LazyLanguages, OfficialPluginsShareOneLuaStateAcrossWorkspaces) {
    const auto rows = analysis::official_rows();
    ASSERT_FALSE(rows.empty());
    const std::size_t loads = plugin::official_plugin_loads();
    EXPECT_EQ(&analysis::official_language(rows.front()),
              &analysis::official_language(rows.front()));
    EXPECT_EQ(plugin::official_plugin_loads(), loads + 1U);

    const fs::path store = scratch_.path() / "store";
    const fs::path a = scratch_.path() / "a";
    const fs::path b = scratch_.path() / "b";
    EXPECT_NE(&session::languages_for(a, store), &session::languages_for(b, store));
    EXPECT_EQ(plugin::official_plugin_loads(), 1U);
}

TEST_F(LazyLanguages, InstalledPluginIsServedPerWorkspaceWithItsOwnLanguageId) {
    const fs::path root = scratch_.path() / "installed";
    const fs::path other = scratch_.path() / "plain";
    const fs::path store = scratch_.path() / "store";
    std::filesystem::create_directories(root);
    std::filesystem::create_directories(other);

    const auto plugin = test::from_source(test::manifest(
        "dialect", "  languages = { { id = \"py-dialect\", extensions = { \".dialect\" } } },\n"));
    const std::vector<plugin::TreeFile> tree = {{"plugin.lua", plugin.source},
                                                {"queries/tags.scm", "(identifier) @n\n"}};
    const std::string content = plugin::content_hash(tree);
    const std::string pin_hash = content;
    const fs::path pinned = store / content.substr(std::string("sha256:").size());
    std::filesystem::create_directories(pinned / "queries");
    const auto write = [](const fs::path& path, const std::string& bytes) {
        std::ofstream out(path, std::ios::binary);
        out << bytes;
    };
    write(pinned / "plugin.lua", plugin.source);
    write(pinned / "queries/tags.scm", "(identifier) @n\n");
    plugin::Lockfile lock;
    lock.plugins.push_back({.name = "dialect",
                            .git = "https://example.com/dialect.git",
                            .ref = "v1",
                            .commit = std::string(40, '1'),
                            .content = pin_hash});
    write(root / "ulsp.lock", plugin::render_lockfile(lock));

    const auto match = session::plugin_for_language(root, store, "py-dialect");
    ASSERT_TRUE(match.has_value());
    EXPECT_EQ(match->plugin->manifest.languages.front().id, "py-dialect");
    const auto* language = session::languages_for(root, store).find("py-dialect");
    ASSERT_NE(language, nullptr);
    EXPECT_EQ(language->grammar().id, "lua") << "plugin language id must differ from grammar id";
    EXPECT_EQ(session::plugin_for_language(other, store, "py-dialect"), std::nullopt);
    EXPECT_EQ(session::languages_for(other, store).find("py-dialect"), nullptr);
}

} // namespace
