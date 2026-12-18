// Steady-state memory guard for a long-lived MCP session (docs/engine/qa.md,
// the nightly soak): the soak's op mix — an out-of-editor edit, every
// read-only tool, `settle` — driven round after round in-process.
//
// - The heap this process holds live, counted by replacing the global
//   allocator in this binary, plateaus: a cache without a bound, a map that
//   never shrinks or state kept per edit would grow it round by round.
// - The edits write no checkpoint (the clock stands still, so the interval
//   never passes). A checkpoint per edit rebuilt the search, compacted the
//   read model and encoded a pack for every edit: tens of MB of transients a
//   second under an agent's edit storm, which the allocator turned into a
//   steadily rising RSS (the nightly soak's slope, 3 MiB/min).
#include "engine/cache/checkpoint.hpp"
#include "engine/core/arena.hpp"
#include "engine/core/thread_pool.hpp"
#include "mcp_fixture.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

// Every block carries its size in a header, so a free knows what it returns.
constexpr std::size_t header = alignof(std::max_align_t);

std::atomic<std::int64_t> g_live{0};
// Blocks of exactly JobArena::block_size: each worker thread's arena, made on
// that worker's first job and kept for its life. Which worker takes a round's
// edit is the scheduler's choice, so a worker's first job (+1 MiB) can land
// after warm-up on a loaded machine. Bounded by the threads, not the rounds:
// counted apart from the live heap, and bounded by the thread count below.
std::atomic<std::int64_t> g_arenas{0};

bool arena_block(std::size_t n) {
    return n == ulsp::core::JobArena::block_size;
}

void* counted(std::size_t n) {
    auto* p = static_cast<unsigned char*>(std::malloc(n + header));
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    std::memcpy(p, &n, sizeof n);
    if (arena_block(n)) {
        g_arenas.fetch_add(1, std::memory_order_relaxed);
    } else {
        g_live.fetch_add(static_cast<std::int64_t>(n), std::memory_order_relaxed);
    }
    return p + header;
}

void release(void* user) noexcept {
    if (user == nullptr) {
        return;
    }
    auto* p = static_cast<unsigned char*>(user) - header;
    std::size_t n = 0;
    std::memcpy(&n, p, sizeof n);
    if (arena_block(n)) {
        g_arenas.fetch_sub(1, std::memory_order_relaxed);
    } else {
        g_live.fetch_sub(static_cast<std::int64_t>(n), std::memory_order_relaxed);
    }
    std::free(p);
}

} // namespace

void* operator new(std::size_t n) {
    return counted(n);
}

void* operator new[](std::size_t n) {
    return counted(n);
}

// The nothrow forms too: a partial override pairs our deletes with someone
// else's news.
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    try {
        return counted(n);
    } catch (...) {
        return nullptr;
    }
}

void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    try {
        return counted(n);
    } catch (...) {
        return nullptr;
    }
}

void operator delete(void* p, const std::nothrow_t&) noexcept {
    release(p);
}

void operator delete[](void* p, const std::nothrow_t&) noexcept {
    release(p);
}

void operator delete(void* p) noexcept {
    release(p);
}

void operator delete[](void* p) noexcept {
    release(p);
}

void operator delete(void* p, std::size_t) noexcept {
    release(p);
}

void operator delete[](void* p, std::size_t) noexcept {
    release(p);
}

namespace ulsp::test {
namespace {

std::int64_t live_bytes() {
    return g_live.load(std::memory_order_relaxed);
}

constexpr int measured_rounds = 90;
constexpr std::int64_t max_growth_per_round = 256;
/// The window a growth is measured over: a multiple of the six files a round
/// edits in turn, so a leak per edit of one of them shows in every window; and
/// short against `measured_rounds`, so a one-off spans few of the windows.
/// The session also holds the odd ~9 KB across a round end or two and lets it
/// go: each such spike moves a few windows either way, and a one-off together
/// with them must still stay under half (24 did not: 406 B/round once).
constexpr std::size_t growth_window = 12;

/// Bytes the live heap gains a round, robust to a one-off: the median, over
/// every `growth_window`-round window of `samples` (one per round end), of
/// what the window gained. A steady leak shows in every window; one retained
/// allocation only in the windows that span it, under half of them.
std::int64_t growth_per_round(const std::vector<std::int64_t>& samples) {
    if (samples.size() <= 3 * growth_window) {
        throw std::invalid_argument("growth_per_round: " + std::to_string(samples.size()) +
                                    " samples; a one-off shows in " +
                                    std::to_string(growth_window) +
                                    " windows, under half of them only past three times that");
    }
    std::vector<std::int64_t> gains;
    for (std::size_t i = 0; i + growth_window < samples.size(); ++i) {
        gains.push_back(samples[i + growth_window] - samples[i]);
    }
    const auto middle = gains.begin() + static_cast<std::ptrdiff_t>(gains.size() / 2);
    std::ranges::nth_element(gains, middle);
    return *middle / static_cast<std::int64_t>(growth_window);
}

class McpMemoryTest : public McpFixture {
protected:
    /// One soak round: an out-of-editor edit, every read-only tool, then
    /// `settle`, so the round ends with the edit integrated and nothing queued.
    void round(int i) {
        static constexpr std::array files = {"src/config.ts", "src/log.ts",     "src/main.ts",
                                             "pkg/store.py",  "pkg/service.py", "go/main.go"};
        const std::string path = files.at(static_cast<std::size_t>(i) % files.size());
        write_file(path, slurp(repo() / path) + "\n");
        for (const auto& [tool, arguments] : tools_) {
            const ToolCall result = call(tool, arguments);
            ASSERT_FALSE(result.is_error) << tool << ": " << result.text;
        }
        const ToolCall settled = call("settle", R"({"timeout_ms":8000})");
        ASSERT_FALSE(settled.is_error) << settled.text;
        harness_.out.forget(); // the test's own copy of every response is not the server's
    }

    std::uint64_t checkpoint_sequence() const {
        return cache::CheckpointReader(cache_dir()).meta().sequence;
    }

    const std::vector<std::pair<std::string, std::string>> tools_ = {
        {"explore", R"({"query":"parseConfig open_store greet Store.get"})"},
        {"search", R"({"query":"config"})"},
        {"symbol", R"({"handle":"open_store"})"},
        {"relations", R"({"handle":"Config","direction":"callers"})"},
        {"impact", R"({"handles":["parseConfig"]})"},
        {"map", R"({"mode":"repo_map"})"},
        {"path", R"({"from":"restart","to":"defaults","allow_heuristic":true})"},
        {"structural_search", R"j({"pattern":"parseConfig($$$)","lang":"typescript"})j"},
        {"status", "{}"},
    };
};

TEST_F(McpMemoryTest, TheSoakOpMixPlateausTheLiveHeapAndWritesNoCheckpointPerEdit) {
    start();
    const auto sequence = checkpoint_sequence();
    // Warm-up: caches fill, the read model reaches its compaction cycle.
    constexpr int warmup = 30;
    for (int i = 0; i < warmup; ++i) {
        ASSERT_NO_FATAL_FAILURE(round(i));
    }
    // Sampled at round ends only: what the session retains between rounds. A
    // tool's transients inside a call are the soak's (its floor gate), not this.
    std::vector<std::int64_t> retained = {live_bytes()};
    for (int i = warmup; i < warmup + measured_rounds; ++i) {
        ASSERT_NO_FATAL_FAILURE(round(i));
        retained.push_back(live_bytes());
    }
    const std::int64_t slope = growth_per_round(retained);
    const std::int64_t highest = *std::ranges::max_element(retained);
    std::printf("live heap: %lld B after warm-up, %lld B after %d more rounds, highest "
                "round-end %lld B, growth %lld B/round\n",
                static_cast<long long>(retained.front()), static_cast<long long>(retained.back()),
                measured_rounds, static_cast<long long>(highest), static_cast<long long>(slope));
    // A plateau, not a slope. The soak's 1 MiB/min at its 4 edits a second is
    // ~4.3 KB an edit; this holds a round to 256 B, which leaves room for what
    // is bounded but still filling here (the settle log keeps the changed
    // paths of its last workspace::EpochLog::retained epochs).
    EXPECT_LT(slope, max_growth_per_round);
    EXPECT_LT(highest - retained.front(), std::int64_t{1} << 20);
    // One arena per thread that ran an extract job, never one per round: the
    // workspace pool's threads (McpFixture::start gives it 2) and `init`'s.
    const auto arenas = g_arenas.load();
    std::printf("job arenas: %lld\n", static_cast<long long>(arenas));
    EXPECT_LE(arenas, static_cast<std::int64_t>(2 + core::default_thread_count()));
    EXPECT_EQ(checkpoint_sequence(), sequence)
        << "an edit storm checkpoints at docs/engine/cache.md's interval, not per edit";
}

// The estimator itself, on made-up round-end samples: what it must catch and
// what it must shrug off.
std::vector<std::int64_t> flat_with_noise(std::int64_t per_round) {
    std::vector<std::int64_t> s;
    for (int i = 0; i <= measured_rounds; ++i) {
        const std::int64_t noise = ((i * 7919) % 13 - 6) * 512; // -3 KB .. +3 KB, no trend
        s.push_back(4'000'000 + per_round * i + noise);
    }
    return s;
}

TEST(GrowthPerRound, AFlatHeapWithNoiseIsNoGrowth) {
    EXPECT_LT(growth_per_round(flat_with_noise(0)), max_growth_per_round);
}

TEST(GrowthPerRound, ALeakOf512BytesARoundFails) {
    EXPECT_GE(growth_per_round(flat_with_noise(512)), max_growth_per_round);
}

TEST(GrowthPerRound, ALeakEverySixthRoundFails) {
    // A leak per edit of one of the six files a round cycles through.
    auto s = flat_with_noise(0);
    for (std::size_t i = 1; i < s.size(); ++i) {
        s[i] += static_cast<std::int64_t>(i / 6) * 6 * 512;
    }
    EXPECT_GE(growth_per_round(s), max_growth_per_round);
}

TEST(GrowthPerRound, ATransientHeldAcrossTheLastRoundEndIsNoGrowth) {
    // What the session does here now and then, and the likely shape of the one
    // macOS failure (19.6 KB over 60 rounds, read off the last sample): ~9 KB
    // held across a round end and let go in the next.
    auto s = flat_with_noise(100);
    for (const std::size_t at : {std::size_t{20}, std::size_t{55}, s.size() - 1}) {
        s[at] += 9 * 1024;
    }
    EXPECT_LT(growth_per_round(s), max_growth_per_round);
}

TEST(GrowthPerRound, OneRetained16KbAllocationAnywhereIsNoGrowth) {
    for (std::size_t at = 1; at < flat_with_noise(0).size(); ++at) {
        auto s = flat_with_noise(0);
        for (std::size_t i = at; i < s.size(); ++i) {
            s[i] += 16 * 1024;
        }
        EXPECT_LT(growth_per_round(s), max_growth_per_round) << "16 KB kept from round " << at;
    }
}

} // namespace
} // namespace ulsp::test
