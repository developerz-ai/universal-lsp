// The registry and its hosts in-process (ADR 0015): lazy creation, demand
// indexing on a cold repo, eviction under the budget and warm reload, the
// grace period, workspace isolation, and the single-writer election between
// hosts of one cache directory.
#include "../core/temp_dir.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/null_watcher.hpp"
#include "engine/watch/watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#if defined(__linux__)
#include <sys/resource.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <future>
#include <memory>
#include <system_error>
#include <thread>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using session::HostState;

constexpr auto deadline = 60s;

class RegistryTest : public testing::Test {
protected:
    fs::path repo(const std::string& name) const { return scratch_.path() / name; }

    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [](const fs::path&) { return std::make_unique<watch::NullWatcher>(); };
        o.host.threads = 2;
        o.host.tick = 5ms;
        o.host.first_chunk = 16;
        o.host.integrate_all_below = 8;
        return o;
    }

    static bool finds(const indexer::IndexSnapshot& snap, const std::string& name) {
        return !indexer::resolve_symbol(snap, name).empty();
    }

    core::FakeClock clock_;
    test::TempDir scratch_;
};

TEST_F(RegistryTest, AColdRepoAnswersFromDemandBeforeItIsFullyIndexedThenSettles) {
    test::make_chain_repo(repo("a"), "alpha", 400);
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo("a"));
    auto& host = lease.host();
    EXPECT_EQ(host.state(), HostState::cold); // nothing read until a request

    const auto first = host.prepare({{}, "alphaFn250"}, {}, deadline);
    ASSERT_TRUE(first.snapshot);
    EXPECT_FALSE(first.timed_out);
    EXPECT_TRUE(finds(*first.snapshot, "alphaFn250"));
    EXPECT_TRUE(finds(*first.snapshot, "alphaFn249")) << "its import is integrated too";
    EXPECT_GT(first.snapshot->status().pending.size(), 0U) << "answered before the full index";
    EXPECT_LT(first.snapshot->files().size(), 400U);

    const auto settled = host.settle({}, deadline);
    ASSERT_FALSE(settled.timed_out);
    EXPECT_EQ(settled.snapshot->status().pending.size(), 0U);
    EXPECT_EQ(settled.snapshot->files().size(), 401U); // + package.json
    EXPECT_EQ(host.state(), HostState::warm);
    EXPECT_EQ(host.status().role, session::CacheRole::writer);
}

TEST_F(RegistryTest, WorkspacesAreKeyedByRealpathAndCreatedLazily) {
    test::make_chain_repo(repo("a"), "alpha", 3);
    fs::create_directory_symlink(repo("a"), repo("link"));
    session::WorkspaceRegistry registry(options());
    EXPECT_TRUE(registry.hosts().empty());
    const session::Lease one = registry.acquire(repo("a"));
    const session::Lease two = registry.acquire(repo("link"));
    EXPECT_EQ(&one.host(), &two.host());
    EXPECT_EQ(registry.hosts().size(), 1U);
    EXPECT_EQ(registry.sessions(), 2U);
    EXPECT_THROW(registry.acquire(repo("missing")), core::ConfigError);
}

TEST_F(RegistryTest, OverBudgetTheLeastRecentlyUsedEvictsAndReloadsWarmFromTheCache) {
    test::make_chain_repo(repo("a"), "alpha", 60);
    test::make_chain_repo(repo("b"), "beta", 60);
    auto o = options();
    std::uint64_t one_workspace = 0;
    {
        session::WorkspaceRegistry registry(o); // builds both caches
        const session::Lease a = registry.acquire(repo("a"));
        const session::Lease b = registry.acquire(repo("b"));
        ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
        ASSERT_FALSE(b.host().settle({}, deadline).timed_out);
        one_workspace = std::max(a.host().memory_bytes(), b.host().memory_bytes());
        ASSERT_GT(one_workspace, 0U);
    }
    o.memory_budget = one_workspace + 1; // room for one
    session::WorkspaceRegistry tight(o);
    const session::Lease ta = tight.acquire(repo("a"));
    const session::Lease tb = tight.acquire(repo("b"));
    ASSERT_TRUE(ta.host().prepare({}, {}, deadline).snapshot);
    clock_.advance(1s);
    ASSERT_TRUE(tb.host().prepare({}, {}, deadline).snapshot);
    EXPECT_EQ(tight.tick(true), 1U);
    EXPECT_EQ(ta.host().state(), HostState::evicted) << "the least recently used goes";
    EXPECT_EQ(ta.host().memory_bytes(), 0U);
    EXPECT_TRUE(tb.host().loaded());

    const auto start = std::chrono::steady_clock::now();
    const auto reloaded = ta.host().prepare({{}, "alphaFn59"}, {}, deadline);
    const auto took = std::chrono::steady_clock::now() - start;
    ASSERT_TRUE(reloaded.snapshot);
    EXPECT_TRUE(finds(*reloaded.snapshot, "alphaFn59"));
    EXPECT_EQ(reloaded.snapshot->status().pending.size(), 0U) << "warm: nothing to re-index";
    EXPECT_EQ(ta.host().state(), HostState::warm);
    RecordProperty(
        "reload_ms",
        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(took).count()));
}

TEST_F(RegistryTest, AWorkspaceWithNoSessionIsEvictedAfterTheGracePeriod) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto o = options();
    o.grace = 10min;
    session::WorkspaceRegistry registry(o);
    std::shared_ptr<session::WorkspaceHost> host;
    {
        const session::Lease lease = registry.acquire(repo("a"));
        ASSERT_TRUE(lease.host().settle({}, deadline).snapshot);
        host = registry.find(repo("a"));
    }
    EXPECT_EQ(registry.tick(true), 0U);
    clock_.advance(9min);
    EXPECT_EQ(registry.tick(true), 0U);
    EXPECT_FALSE(registry.idle());
    clock_.advance(2min);
    EXPECT_EQ(registry.tick(true), 1U);
    EXPECT_EQ(host->state(), HostState::evicted);
    EXPECT_TRUE(registry.idle());
    EXPECT_EQ(registry.hosts().size(), 1U) << "evicted, still listed by status";
}

#if defined(__linux__)
std::size_t live_threads() {
    std::size_t n = 0;
    for (const auto& entry : fs::directory_iterator("/proc/self/task")) {
        (void)entry;
        ++n;
    }
    return n;
}

TEST_F(RegistryTest, AWorkspaceHoldsThreadsOnlyWhileLoaded) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    std::thread([] {}).join(); // a sanitizer runtime's own thread, if any, starts now
    // The kernel lists an exiting thread a moment past its join, so `before` may
    // still count the one just joined: "no thread added" is `<=`, never `==`.
    const std::size_t before = live_threads();
    session::WorkspaceRegistry registry(options());
    {
        const session::Lease lease = registry.acquire(repo("a"));
        EXPECT_LE(live_threads(), before) << "cold: nothing runs until a request";
        ASSERT_TRUE(lease.host().settle({}, deadline).snapshot);
        EXPECT_GT(live_threads(), before) << "loaded: the host thread and its pool";
    }
    clock_.advance(registry.options().grace + 1s);
    EXPECT_EQ(registry.tick(true), 1U);
    EXPECT_TRUE(registry.idle());
    EXPECT_TRUE(test::wait_until([&] { return live_threads() <= before; }))
        << "evicted: host thread and pool joined; " << live_threads() << " vs " << before;

    const session::Lease again = registry.acquire(repo("a"));
    ASSERT_TRUE(again.host().settle({}, deadline).snapshot) << "a request restarts it";
    EXPECT_GT(live_threads(), before);
}
#endif

TEST_F(RegistryTest, OneWriterPerCacheDirectoryReadersReloadAndTakeOver) {
    test::make_chain_repo(repo("a"), "alpha", 30);
    auto writer_registry = std::make_unique<session::WorkspaceRegistry>(options());
    session::WorkspaceRegistry reader_registry(options());
    auto writer_lease = std::make_unique<session::Lease>(writer_registry->acquire(repo("a")));
    const session::Lease reader = reader_registry.acquire(repo("a"));
    ASSERT_TRUE(writer_lease->host().prepare({}, {}, deadline).snapshot);
    ASSERT_TRUE(reader.host().prepare({}, {}, deadline).snapshot);
    EXPECT_EQ(writer_lease->host().status().role, session::CacheRole::writer);
    EXPECT_EQ(reader.host().status().role, session::CacheRole::reader);

    // The writer completes and checkpoints; the reader notices and reloads.
    ASSERT_FALSE(writer_lease->host().settle({}, deadline).timed_out);
    ASSERT_TRUE(test::wait_until([&] { return reader.host().status().reloads > 0; }));
    EXPECT_TRUE(test::wait_until([&] { return reader.host().status().files_pending == 0; }));

    // The writer leaves; the reader takes the lock, re-walks and writes from now on.
    test::write_file(repo("a") / "src/new.ts",
                     "export function freshOne(): number { return 1; }\n");
    writer_lease.reset();
    writer_registry.reset();
    ASSERT_TRUE(test::wait_until(
        [&] { return reader.host().status().role == session::CacheRole::writer; }));
    const auto settled = reader.host().settle({}, deadline);
    EXPECT_TRUE(finds(*settled.snapshot, "freshOne"));
}

// `ulsp serve --no-daemon` destroys its registry when the session ends. The
// watcher factory runs on the host thread just before the first walk: held
// there until the host's destructor has asked that thread to stop, the whole
// first index is still ahead of it, and none of it may run.
TEST_F(RegistryTest, ClosingDuringTheFirstIndexDoesNotFinishIt) {
    test::make_chain_repo(repo("a"), "alpha", 400);
    std::promise<void> opening;
    std::promise<void> stopping;
    auto o = options();
    o.host.watcher = [&](const fs::path&) {
        opening.set_value();
        EXPECT_EQ(stopping.get_future().wait_for(deadline), std::future_status::ready);
        return std::make_unique<watch::NullWatcher>();
    };
    o.host.stop_requested = [&] { stopping.set_value(); };
    fs::path cache_dir;
    {
        session::WorkspaceRegistry registry(o);
        const session::Lease lease = registry.acquire(repo("a"));
        cache_dir = lease.host().status().cache_dir;
        EXPECT_TRUE(lease.host().settle({}, 0ms).timed_out); // queued, answered without it
        ASSERT_EQ(opening.get_future().wait_for(deadline), std::future_status::ready);
    }
    EXPECT_FALSE(fs::exists(cache_dir / "index.ulix")) << "the first index ran to the end";

    session::WorkspaceRegistry next(options());
    const session::Lease lease = next.acquire(repo("a"));
    const auto settled = lease.host().settle({}, deadline);
    ASSERT_FALSE(settled.timed_out);
    EXPECT_EQ(settled.snapshot->files().size(), 401U);
}

// The root goes away (a worktree removed under a live session) while a reader
// reopens the cache to take over writing. The reopen fails; the requests after
// it must be told why, and must work again once the root is back.
TEST_F(RegistryTest, AReaderWhoseReopenFailsSaysSoAndRecovers) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto writer_registry = std::make_unique<session::WorkspaceRegistry>(options());
    session::WorkspaceRegistry reader_registry(options());
    auto writer_lease = std::make_unique<session::Lease>(writer_registry->acquire(repo("a")));
    ASSERT_FALSE(writer_lease->host().settle({}, deadline).timed_out);
    const session::Lease reader = reader_registry.acquire(repo("a"));
    ASSERT_TRUE(reader.host().prepare({}, {}, deadline).snapshot);
    ASSERT_EQ(reader.host().status().role, session::CacheRole::reader);

    fs::rename(repo("a"), repo("moved"));
    writer_lease.reset();
    writer_registry.reset();
    ASSERT_TRUE(test::wait_until([&] { return !reader.host().status().problem.empty(); }));
    EXPECT_THROW(static_cast<void>(reader.host().prepare({}, {}, deadline)), core::IoError);
    EXPECT_FALSE(reader.host().loaded());

    fs::rename(repo("moved"), repo("a"));
    const auto back = reader.host().settle({}, deadline);
    ASSERT_FALSE(back.timed_out);
    EXPECT_TRUE(finds(*back.snapshot, "alphaFn4"));
}

#if defined(__linux__)
// A request that cannot start the host's thread fails; it must not leave the
// host believing a thread runs, or every later request waits out its deadline.
TEST_F(RegistryTest, AHostWhoseThreadCouldNotStartStartsOneForTheNextRequest) {
    test::make_chain_repo(repo("a"), "alpha", 3);
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo("a"));

    struct NoNewThreads {
        rlimit before{};

        NoNewThreads() {
            EXPECT_EQ(::getrlimit(RLIMIT_NPROC, &before), 0);
            const rlimit none{0, before.rlim_max};
            EXPECT_EQ(::setrlimit(RLIMIT_NPROC, &none), 0);
        }

        ~NoNewThreads() { EXPECT_EQ(::setrlimit(RLIMIT_NPROC, &before), 0); }

        NoNewThreads(const NoNewThreads&) = delete;
        NoNewThreads& operator=(const NoNewThreads&) = delete;
        NoNewThreads(NoNewThreads&&) = delete;
        NoNewThreads& operator=(NoNewThreads&&) = delete;
    };

    {
        const NoNewThreads limit;
        bool limited = false;
        try {
            std::thread([] {}).join();
        } catch (const std::system_error&) {
            limited = true;
        }
        if (!limited) {
            GTEST_SKIP() << "RLIMIT_NPROC does not bind this user (root)";
        }
        EXPECT_THROW(static_cast<void>(lease.host().prepare({}, {}, deadline)), std::system_error);
        EXPECT_FALSE(lease.host().has_thread());
    }
    EXPECT_FALSE(lease.host().settle({}, deadline).timed_out);
}
#endif

/// Debug and sanitizer builds time nothing meaningful; the release lane does.
bool timing_meaningful() {
#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
    return true;
#else
    return std::getenv("ULSP_TIMING_TESTS") != nullptr;
#endif
}

std::chrono::nanoseconds p99(std::vector<std::chrono::nanoseconds> samples) {
    std::ranges::sort(samples);
    return samples[samples.size() * 99 / 100];
}

TEST_F(RegistryTest, APathologicalWorkspaceDoesNotMoveAnothersP99) {
    // The storm is sized for the P99 assertion, which only an optimised build
    // makes (timing_meaningful). Elsewhere a tenth of it still runs every path —
    // the pool at every core, a settle beside live queries — in a tenth the time.
    const int scale = timing_meaningful() ? 10 : 1;
    test::make_chain_repo(repo("b"), "beta", 200);
    test::make_chain_repo(repo("a"), "alpha", 300 * scale);
    std::string huge = "export const table = [\n";
    for (int i = 0; i < 20000 * scale; ++i) {
        huge += "  " + std::to_string(i) + ",\n";
    }
    test::write_file(repo("a") / "src/generated.ts", huge + "];\n");
    auto o = options();
    o.host.threads = 0; // every core: the pathological one takes all it can
    session::WorkspaceRegistry registry(o);
    const session::Lease b = registry.acquire(repo("b"));
    ASSERT_FALSE(b.host().settle({}, deadline).timed_out);
    // At least 300 queries; under load, for as long as the storm lasts.
    const auto measure = [&](const std::function<bool()>& more) {
        std::vector<std::chrono::nanoseconds> samples;
        for (int i = 0; i < 300 || more(); ++i) {
            const auto start = std::chrono::steady_clock::now();
            const auto answer =
                b.host().prepare({{}, "betaFn" + std::to_string(i % 200)}, {}, deadline);
            (void)indexer::search(*answer.snapshot, "betaFn" + std::to_string(i % 200), 10);
            samples.push_back(std::chrono::steady_clock::now() - start);
        }
        return p99(samples);
    };
    const auto baseline = measure([] { return false; });
    const session::Lease a = registry.acquire(repo("a"));
    auto storm = std::async(std::launch::async, [&] { return a.host().settle({}, deadline); });
    const auto loaded = measure(
        [&] { return storm.wait_for(std::chrono::seconds{0}) != std::future_status::ready; });
    EXPECT_FALSE(storm.get().timed_out);
    RecordProperty("storm_files", std::to_string(a.host().status().files_done));
    RecordProperty("baseline_p99_us", std::to_string(baseline.count() / 1000));
    RecordProperty("loaded_p99_us", std::to_string(loaded.count() / 1000));
    if (timing_meaningful()) {
        EXPECT_LE(loaded.count(), baseline.count() * 110 / 100)
            << "baseline " << baseline.count() << "ns, under load " << loaded.count() << "ns";
    }
}

// The other pathological shape (plan 101 slice 16): a watch storm — an agent
// rewriting a whole repository on disk, round after round, with no protocol
// edit signal. The storm is integrated through the native watcher by the
// host's own background work (no settle asked for it), while the neighbour's
// queries keep their p99.
TEST_F(RegistryTest, AWatchStormInOneWorkspaceDoesNotMoveAnothersP99) {
    test::make_chain_repo(repo("b"), "beta", 200);
    test::make_chain_repo(repo("a"), "alpha", 400);
    const core::SystemClock wall; // the watcher's debounce runs on real time
    auto o = options();
    o.host.clock = &wall;
    o.host.threads = 0;
    o.host.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
    session::WorkspaceRegistry registry(o);
    const session::Lease b = registry.acquire(repo("b"));
    const session::Lease a = registry.acquire(repo("a"));
    ASSERT_FALSE(b.host().settle({}, deadline).timed_out);
    ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
    const auto query = [&](int i) {
        const auto start = std::chrono::steady_clock::now();
        const std::string name = "betaFn" + std::to_string(i % 200);
        const auto answer = b.host().prepare({{}, name}, {}, deadline);
        (void)indexer::search(*answer.snapshot, name, 10);
        return std::chrono::steady_clock::now() - start;
    };
    std::vector<std::chrono::nanoseconds> quiet;
    for (int i = 0; i < 300; ++i) {
        quiet.push_back(query(i));
    }
    // Every file of `a` rewritten, round after round, until enough of b's
    // queries overlapped a's integration work.
    std::atomic<bool> stop{false};

    // Stops the storm on every way out of this test, a failed ASSERT included:
    // the future's destructor waits for the writer, which would never end.
    struct StopOnExit {
        explicit StopOnExit(std::atomic<bool>& f) : flag(f) {}

        ~StopOnExit() { flag.store(true); }

        StopOnExit(const StopOnExit&) = delete;
        StopOnExit& operator=(const StopOnExit&) = delete;
        StopOnExit(StopOnExit&&) = delete;
        StopOnExit& operator=(StopOnExit&&) = delete;

        std::atomic<bool>& flag;
    };

    auto storm = std::async(std::launch::async, [&] {
        for (int round = 0; !stop.load(); ++round) {
            for (int i = 0; i < 400; ++i) {
                test::write_file(repo("a") / ("src/d" + std::to_string(i / 10)) /
                                     ("alpha_" + std::to_string(i) + ".ts"),
                                 "export function alphaFn" + std::to_string(i) +
                                     "(): number { return " + std::to_string(round) + "; }\n");
            }
        }
    });
    // A sample counts only if a background integration of `a` was in flight
    // at some point while it ran: begun by its end, not finished by its start.
    // Pooling the samples taken between bursts would let a slow overlap hide
    // under the p99 of fast ones.
    const StopOnExit stopper{stop};
    std::vector<std::chrono::nanoseconds> stormy;
    std::size_t taken = 0;
    for (int i = 0; stormy.size() < 300; ++i) {
        const auto before = a.host().integrations();
        const auto took = query(i);
        if (a.host().integrations().begun > before.finished) {
            stormy.push_back(took);
        }
        ASSERT_LT(++taken, 2'000'000U) << "a's integration never overlapped b's queries";
    }
    stop.store(true);
    storm.get();
    // The storm went through the watcher and the host's own background work.
    test::write_file(repo("a") / "src/d0/alpha_0.ts", "export function stormMarker() {}\n");
    EXPECT_TRUE(test::wait_until([&] { return finds(*a.host().latest(), "stormMarker"); },
                                 std::chrono::seconds{60}));
    RecordProperty("quiet_p99_us", std::to_string(p99(quiet).count() / 1000));
    RecordProperty("storm_p99_us", std::to_string(p99(stormy).count() / 1000));
    RecordProperty("samples_taken", std::to_string(taken));
    if (timing_meaningful()) {
        EXPECT_LE(p99(stormy).count(), p99(quiet).count() * 110 / 100)
            << "quiet " << p99(quiet).count() << "ns, overlapping a's integration "
            << p99(stormy).count() << "ns";
    }
}

// The admission and idle-eviction cases live beside each other in this header,
// included inside the RegistryTest fixture rather than as a separate suite.
#include "registry_admission_tests.hpp"

} // namespace
