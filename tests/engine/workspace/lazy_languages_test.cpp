// The builtin language registry runs every official plugin's Lua: 87% of what a
// runner executed before its first reply (docs/engine/performance.md, "Lazy
// loading"). A process that hosts workspaces must not pay for it until one of
// them loads. Each test is its own process (ctest runs one test per process), so
// the load counter starts at zero in each.
#include "../core/temp_dir.hpp"
#include "../daemon/repo_fixture.hpp"
#include "engine/index/queries.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/null_watcher.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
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

    const auto answer = lease.host().settle({}, 60s);
    ASSERT_TRUE(answer.snapshot);
    EXPECT_FALSE(indexer::resolve_symbol(*answer.snapshot, "alphaFn2").empty());
    EXPECT_EQ(plugin::official_plugin_loads(), 1U);
}

TEST_F(LazyLanguages, ARegistryThatIsNamedIsTheOneUsed) {
    const analysis::parse::LanguageRegistry none{std::vector<analysis::parse::LanguageSpec>{}};
    session::HostOptions host = options().host;
    host.registry = &none;
    EXPECT_EQ(&session::languages(host), &none);
    EXPECT_EQ(plugin::official_plugin_loads(), 0U);
}

TEST_F(LazyLanguages, ConcurrentFirstUsesShareOneLoad) {
    const session::HostOptions host = options().host;
    constexpr int threads = 8;
    std::latch start(1);
    std::vector<const analysis::parse::LanguageRegistry*> seen(threads, nullptr);
    {
        std::vector<std::jthread> pool;
        for (int i = 0; i < threads; ++i) {
            pool.emplace_back([&, i] {
                start.wait();
                seen[static_cast<std::size_t>(i)] = &session::languages(host);
                session::drop_queries(host);
            });
        }
        start.count_down();
    }
    for (const auto* registry : seen) {
        EXPECT_EQ(registry, seen.front());
    }
    EXPECT_NE(seen.front()->find("python"), nullptr);
    EXPECT_EQ(plugin::official_plugin_loads(), 1U);
}

} // namespace
