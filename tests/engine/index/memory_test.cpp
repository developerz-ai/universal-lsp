// Memory regression guard (docs/engine/performance.md, deterministic
// counters): heap bytes allocated by each phase of a warm start on the
// polyglot fixture, counted by replacing the global allocator in this binary.
// Pinned with headroom; a change that adds a copy of the facts, rebuilds the
// read model on load, or decodes what a warm query does not need fails here
// long before it shows up as RSS on a big repository.
//
// To re-pin after a deliberate change: run the test, read the measured
// numbers from its output, update the budgets below and say why in the PR.
#include "index_fixture.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace {

std::atomic<std::uint64_t> g_bytes{0};
std::atomic<std::uint64_t> g_calls{0};

void* counted(std::size_t n) {
    g_bytes.fetch_add(n, std::memory_order_relaxed);
    g_calls.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n == 0 ? 1 : n)) {
        return p;
    }
    throw std::bad_alloc();
}

} // namespace

void* operator new(std::size_t n) {
    return counted(n);
}

void* operator new[](std::size_t n) {
    return counted(n);
}

// The nothrow forms too: a partial override pairs our deletes with someone
// else's news, which ASan reports as alloc-dealloc-mismatch.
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
    std::free(p);
}

void operator delete[](void* p, const std::nothrow_t&) noexcept {
    std::free(p);
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete[](void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace ulsp::test {
namespace {

struct Counted {
    std::uint64_t bytes = 0;
    std::uint64_t calls = 0;
};

template <class F>
Counted count(F&& fn) {
    const auto bytes = g_bytes.load();
    const auto calls = g_calls.load();
    fn();
    return {g_bytes.load() - bytes, g_calls.load() - calls};
}

class MemoryTest : public IndexFixture {};

TEST_F(MemoryTest, WarmStartPhasesStayWithinTheirAllocationBudgets) {
    {
        auto index = open();
        index->settle();
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    std::unique_ptr<indexer::WorkspaceIndex> warm;
    const Counted head = count([&] { warm = open(); });
    // A warm answer: facts and records decode, the read model maps (zero-copy).
    const Counted answers = count([&] { warm->load_answers(); });
    // Going live: the graph loads, resolver and materializer restore — the
    // resolver shares the records' facts, it copies none.
    const Counted live = count([&] { warm->prepare_live().wait(); });
    spit(repo() / "src/log.ts", slurp(repo() / "src/log.ts") + "\n// edit\n");
    const Counted save = count([&] { warm->settle(); });
    // The checkpoint after it streams the changed chunks into a pack: no copy
    // of the whole index, no decoded resolutions held at once.
    const Counted checkpoint = count([&] { ASSERT_TRUE(warm->checkpoint().has_value()); });
    std::printf(
        "measured: head %llu B / %llu calls, answers %llu B / %llu, live %llu B / %llu, "
        "save %llu B / %llu, checkpoint %llu B / %llu\n",
        static_cast<unsigned long long>(head.bytes), static_cast<unsigned long long>(head.calls),
        static_cast<unsigned long long>(answers.bytes),
        static_cast<unsigned long long>(answers.calls), static_cast<unsigned long long>(live.bytes),
        static_cast<unsigned long long>(live.calls), static_cast<unsigned long long>(save.bytes),
        static_cast<unsigned long long>(save.calls),
        static_cast<unsigned long long>(checkpoint.bytes),
        static_cast<unsigned long long>(checkpoint.calls));
    EXPECT_LT(answers.bytes, 355'000U); // measured 315'215 (gcc 13, dev)
#if defined(_MSVC_STL_VERSION)
    EXPECT_LT(live.bytes, 145'000U); // measured 128'031 on Windows clang-cl dev
#else
    EXPECT_LT(live.bytes, 105'000U); // measured 89'591: no second edge-owner map
#endif
    EXPECT_LT(save.bytes, 2'150'000U);       // measured 1'867'018
    EXPECT_LT(checkpoint.bytes, 2'150'000U); // measured 1'868'301, most of it the search index
}

} // namespace
} // namespace ulsp::test
