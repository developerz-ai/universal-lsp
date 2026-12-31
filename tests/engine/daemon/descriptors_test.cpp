// A daemon lives for days and loads, edits and evicts workspace after workspace.
// A descriptor that one cycle keeps (a watcher, a cache file, a lock, a pipe)
// is a leak the suite only sees as "too many open files" much later, under a
// lower limit or a slower build (#345). Each cycle here must hand back every
// descriptor it took.
#include "../core/temp_dir.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <string>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

#if !defined(_WIN32)
std::ptrdiff_t open_descriptors() {
    return std::distance(fs::directory_iterator("/dev/fd"), fs::directory_iterator());
}

// One load, one out-of-editor edit integrated through the native watcher, one
// eviction. The first cycle may open what the process keeps for good (the
// compiled queries' files, a sanitizer's own); every later one returns to it.
// Each measured cycle is a workspace never seen before, so one kept per
// distinct path shows as surely as one kept per cycle.
TEST(DaemonDescriptors, LoadingEditingAndEvictingAWorkspaceReturnsEveryDescriptor) {
    const test::TempDir scratch;
    const core::SystemClock wall; // the watcher's debounce runs on real time
    session::RegistryOptions o;
    o.host.registry = &analysis::parse::LanguageRegistry::builtin();
    o.host.clock = &wall;
    o.host.cache_env.xdg_cache_home = (scratch.path() / "cache").string();
    o.host.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
    o.host.threads = 2;
    o.grace = 0s;
    session::WorkspaceRegistry registry(o);

    const auto cycle = [&](int round) {
        const fs::path repo = scratch.path() / ("w" + std::to_string(round));
        test::make_chain_repo(repo, "alpha", 5);
        test::write_file(repo / "ulsp.toml", "[watch]\nquiet = \"50ms\"\nmax_wait = \"200ms\"\n");
        {
            const session::Lease lease = registry.acquire(repo);
            ASSERT_TRUE(lease.host().settle({}, 60s).snapshot);
            const std::string name = "editedFn" + std::to_string(round);
            test::write_file(repo / "src/d0/edited.ts",
                             "export function " + name + "(): number { return 1; }\n");
            ASSERT_TRUE(test::wait_until(
                [&] {
                    const auto snap = lease.host().settle({}, 60s).snapshot;
                    return snap && !indexer::resolve_symbol(*snap, name).empty();
                },
                60s))
                << "the edit on disk is integrated without a protocol signal";
        }
        ASSERT_EQ(registry.tick(true), 1U);
        ASSERT_TRUE(registry.idle());
    };

    cycle(0);
    const auto settled = open_descriptors();
    for (int round = 1; round <= 2; ++round) {
        cycle(round);
        EXPECT_EQ(open_descriptors(), settled) << "round " << round << " kept a descriptor";
    }
}
#endif

#if defined(__linux__)
std::ptrdiff_t threads() {
    return std::distance(fs::directory_iterator("/proc/self/task"), fs::directory_iterator());
}

session::RegistryOptions of_eight_threads(const test::TempDir& scratch, const core::Clock& wall) {
    session::RegistryOptions o;
    o.host.registry = &analysis::parse::LanguageRegistry::builtin();
    o.host.clock = &wall;
    o.host.cache_env.xdg_cache_home = (scratch.path() / "cache").string();
    o.host.threads = 8;
    o.host.tick = 5ms;
    return o;
}

// It had two for each core and one more for as long as it was loaded, and a daemon holds a
// workspace for each worktree somebody works in.
TEST(DaemonDescriptors, AWorkspaceThatIsIndexedHasThreeThreads) {
    const test::TempDir scratch;
    const core::SystemClock wall;
    auto o = of_eight_threads(scratch, wall);
    o.host.rest_after = 50ms;
    session::WorkspaceRegistry registry(o);
    const fs::path repo = scratch.path() / "repo";
    test::make_chain_repo(repo, "alpha", 40);
    const core::BackgroundPool first(1); // ThreadSanitizer's own thread begins with the first one
    const auto before = threads();
    const session::Lease lease = registry.acquire(repo);
    const auto expect_three = [&](const char* when) {
        EXPECT_EQ(lease.host().state(), session::HostState::warm) << when;
        EXPECT_TRUE(test::wait_until([&] { return threads() <= before + 3; }, 60s))
            << when << ", " << threads() - before << ": its own, and one of each pool";
    };
    ASSERT_TRUE(lease.host().settle({}, 60s).snapshot);
    expect_three("indexed");
    test::write_file(repo / "src/saved.ts", "export function saved(): void {}\n");
    const auto saved = lease.host().settle({}, 60s).snapshot;
    ASSERT_TRUE(saved);
    ASSERT_FALSE(indexer::resolve_symbol(*saved, "saved").empty());
    expect_three("after a save");
}

// They ended at the second quiet tick, so they began and ended with every save of an agent, and
// what each left behind of the heap made the server grow by 3 to 8 MiB a minute (`bin/qa soak`).
TEST(DaemonDescriptors, ThreadsDoNotEndBetweenTwoSaves) {
    const test::TempDir scratch;
    const core::SystemClock wall;
    session::WorkspaceRegistry registry(of_eight_threads(scratch, wall));
    const fs::path repo = scratch.path() / "repo";
    test::make_chain_repo(repo, "alpha", 40);
    const core::BackgroundPool first(1);
    const auto before = threads();
    const session::Lease lease = registry.acquire(repo);
    ASSERT_TRUE(lease.host().settle({}, 60s).snapshot);
    const auto indexed = threads();
    ASSERT_GT(indexed, before + 3) << "forty files take more than one worker";
    EXPECT_FALSE(test::wait_until([&] { return threads() < indexed; }, 500ms))
        << "a hundred ticks and no ten seconds";
}
#endif

} // namespace
