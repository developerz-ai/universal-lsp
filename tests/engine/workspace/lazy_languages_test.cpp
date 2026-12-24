// An official plugin's Lua runs when its language is first used: all of them used
// to run before the first answer, a third of a warm query
// (docs/engine/performance.md, "Lazy loading"). A process pays for the languages
// whose files it extracts, and one that answers from a cache for none. Each test
// is its own process (ctest runs one test per process), so the load counter starts
// at zero in each.
#include "../core/temp_dir.hpp"
#include "../daemon/repo_fixture.hpp"
#include "engine/cache/location.hpp"
#include "engine/index/index_stats.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/workspace_index.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/null_watcher.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <latch>
#include <memory>
#include <thread>
#include <utility>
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

    const auto answer = lease.host().settle({}, 60s);
    ASSERT_TRUE(answer.snapshot);
    EXPECT_FALSE(indexer::resolve_symbol(*answer.snapshot, "alphaFn2").empty());
    EXPECT_EQ(plugin::official_plugin_loads(), 1U) << "a TypeScript repository needs one plugin";
}

#if !defined(_WIN32)
// The cache is written by a process of its own: in this one the languages would
// be loaded already. It is read as a CLI verb reads it: a daemon that writes the cache
// loads the graph behind its first answer, and with it the languages the graph has.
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
    core::BackgroundPool pool(2);
    indexer::IndexOptions o;
    o.registry = {std::shared_ptr<const void>{}, &session::languages(options().host)};
    o.pool = &pool;
    o.clock = &clock_;
    o.cache_dir = cache::cache_dir_for(repo, options().host.cache_env);
    indexer::WorkspaceIndex index(repo, std::move(o));
    index.load_answers();
    const auto answer = index.settle();
    EXPECT_EQ(index.load_report().source, indexer::LoadReport::Source::own);
    EXPECT_FALSE(indexer::resolve_symbol(*answer.snapshot, "alphaFn2").empty());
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
        EXPECT_FALSE(indexer::declared_tier(*language).empty());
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

} // namespace
