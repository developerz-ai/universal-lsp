// Memory regression guard (docs/engine/performance.md, deterministic
// counters): heap bytes allocated by each phase of a warm start on the
// polyglot fixture, counted by replacing the global allocator in this binary.
// Pinned with headroom; a change that adds a copy of the facts, rebuilds the
// read model on load, or decodes what a warm query does not need fails here
// long before it shows up as RSS on a big repository.
//
// To re-pin after a deliberate change: run the test, read the measured
// numbers from its output, update the budgets below and say why in the PR.
#include "analysis/support/strings.hpp"
#include "index_fixture.hpp"
#include "qualified_names.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace {

std::atomic<std::uint64_t> g_bytes{0};
std::atomic<std::uint64_t> g_calls{0};

constexpr auto never_fail = std::numeric_limits<std::size_t>::max();
thread_local std::size_t allocations_until_failure = never_fail;

class FailAllocation {
public:
    explicit FailAllocation(std::size_t after) { allocations_until_failure = after; }

    ~FailAllocation() { allocations_until_failure = never_fail; }

    FailAllocation(const FailAllocation&) = delete;
    FailAllocation& operator=(const FailAllocation&) = delete;
};

void* counted(std::size_t n) {
    if (allocations_until_failure != never_fail) {
        if (allocations_until_failure == 0) {
            throw std::bad_alloc();
        }
        --allocations_until_failure;
    }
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
    // resolver decodes each file's surface (resolve::FactsSource), no reference.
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
#if defined(_MSVC_STL_VERSION)
    EXPECT_LT(answers.bytes, 355'000U);
    EXPECT_LT(live.bytes, 145'000U); // measured 128'031 on Windows clang++ dev before compaction
#else
    EXPECT_LT(answers.bytes, 342'000U); // measured 303'323 (gcc 13, dev): bodies behind pointers
    EXPECT_LT(live.bytes, 94'000U);     // measured 81'372: surfaces only, no references
#endif
    EXPECT_LT(save.bytes, 2'150'000U);       // measured 1'867'018
    EXPECT_LT(checkpoint.bytes, 2'150'000U); // measured 1'868'301, most of it the search index
}

TEST(EngineStringPoolMemory, FailedInternLeavesTheNextIdAndExistingViewsIntact) {
    const std::string long_key(131'072, 'x');
    std::size_t failed = 0;
    for (std::size_t after = 0; after < 16; ++after) {
        analysis::StringPool pool;
        ASSERT_EQ(pool.intern("first"), 0U);
        const auto first = pool.str(0);
        try {
            FailAllocation fail(after);
            (void)pool.intern(long_key);
        } catch (const std::bad_alloc&) {
            ++failed;
            EXPECT_EQ(pool.size(), 1U);
            EXPECT_EQ(pool.str(0).data(), first.data());
            EXPECT_EQ(first, "first");
            EXPECT_FALSE(pool.find(long_key));
            EXPECT_EQ(pool.intern("second"), 1U);
            continue;
        }
        EXPECT_EQ(pool.find(long_key), 1U);
        break;
    }
    EXPECT_GT(failed, 0U);
}

TEST(EngineStringPoolMemory, QualifiedNamesDoNotAllocateAStringPerId) {
    constexpr std::string_view prefix =
        "qualified.namespace.of.a.package.with.many.similar.member_names.";
    std::array<char, 80> text{};
    std::ranges::copy(prefix, text.begin());
    analysis::StringPool pool;
    const Counted interned = count([&] {
        for (std::uint32_t i = 0; i < 4096; ++i) {
            const auto digits = std::to_chars(text.data() + prefix.size(), text.end(), i);
            (void)pool.intern({text.data(), digits.ptr});
        }
    });
    EXPECT_EQ(pool.size(), 4096U);
    EXPECT_LT(interned.calls, 100U);
}

analysis::resolve::FileRecord name_posting_record(std::uint32_t count, std::uint32_t key_base) {
    using namespace analysis;
    auto facts = std::make_shared<extract::FileFacts>();
    facts->package = "test_package";
    facts->defs.kind.assign(count, extract::DefKind::function);
    facts->defs.visibility.assign(count, extract::Visibility::file);
    facts->defs.parent.assign(count, extract::kNone);
    resolve::FileRecord record;
    record.source = resolve::in_memory(std::move(facts));
    record.package = 17;
    record.family = 29;
    std::vector<std::pair<Sid, std::uint32_t>> by_name;
    for (std::uint32_t d = 0; d < count; ++d) {
        const auto name = d % 2;
        record.def_name.push_back(name);
        record.def_qname.push_back(key_base + d);
        by_name.emplace_back(name, d);
    }
    record.by_name = resolve::Index(std::move(by_name));
    return record;
}

TEST(EngineQualifiedNamesMemory, SingletonQualifiedNamesDoNotAllocatePerDefinition) {
    const auto record = name_posting_record(4096, 10);
    analysis::resolve::QualifiedNames names;
    const auto added = count([&] { names.add(0, record); });
    EXPECT_EQ(names.by_name(0).size(), 2048U);
    EXPECT_EQ(names.by_qname(10).size(), 1U);
    EXPECT_LT(added.calls, 180U);
    const auto removed = count([&] { names.remove(0, record); });
    EXPECT_EQ(removed.calls, 0U);
    EXPECT_TRUE(names.by_name(0).empty());
    EXPECT_TRUE(names.in_package(record.package).empty());
}

TEST(EngineQualifiedNamesMemory, RemovingAndReaddingPreservesFullPostingOrderAndFlags) {
    const auto first = name_posting_record(260, 10);
    auto second = name_posting_record(4, 10);
    second.header = true;
    analysis::resolve::QualifiedNames names;
    names.add(2, first);
    names.add(7, second);
    const auto original = names.by_name(0);
    ASSERT_EQ(original.size(), 132U);
    const auto qualified = names.by_qname(10).begin();
    EXPECT_EQ(qualified->ref.file, 2U);
    EXPECT_EQ(qualified->ref.def, 0U);

    names.remove(2, first);
    ASSERT_EQ(names.by_qname(10).size(), 1U);
    EXPECT_EQ(names.by_qname(10).begin()->ref.file, 7U);
    names.add(2, first);
    const auto readded = names.by_name(0);
    ASSERT_EQ(readded.size(), 132U);
    std::uint32_t row = 0;
    for (const auto& entry : readded) {
        const auto expect_second = row < 2;
        EXPECT_EQ(entry.ref.file, expect_second ? 7U : 2U);
        EXPECT_EQ(entry.ref.def, expect_second ? row * 2 : (row - 2) * 2);
        EXPECT_EQ(entry.family, 29U);
        EXPECT_EQ(entry.file_local, !expect_second);
        EXPECT_TRUE(entry.global);
        ++row;
    }
    EXPECT_EQ(names.in_package(first.package)[0], 7U);
    EXPECT_EQ(names.in_package(first.package)[1], 2U);
}

TEST(EngineQueryGraphMemory, PackedEdgesDoNotAllocateAnExpandedArrayOnAdoption) {
    constexpr std::uint32_t edges = 32768;
    const std::array<std::uint64_t, 2> ids{1, 2};
    const std::array<std::uint64_t, 2> files{4, 9};
    const std::array<std::uint64_t, 2> rows{indexer::kNoIndex, 6};
    const auto packed_ids = core::PackedScalarColumn::encode(ids, 8);
    const auto packed_files = core::PackedScalarColumn::encode(files, 4);
    const auto packed_rows = core::PackedScalarColumn::encode(rows, 4);
    std::vector<indexer::QueryEdge> endpoints;
    endpoints.reserve(edges);
    for (std::uint32_t i = 0; i < edges; ++i) {
        endpoints.push_back({1, static_cast<std::uint16_t>(i),
                             analysis::graph::EdgeKind::calls_candidate,
                             analysis::graph::Provenance::heuristic});
    }
    const std::string out = indexer::QueryEdges::pack(endpoints);
    for (auto& edge : endpoints) {
        edge.node = 0;
    }
    const std::string in = indexer::QueryEdges::pack(endpoints);
    EXPECT_LT(out.size(), edges); // less than one byte per edge for this ramp
    EXPECT_LT(in.size(), edges);
    const std::array<std::uint64_t, 3> out_offsets{0, edges, edges};
    const std::array<std::uint64_t, 3> in_offsets{0, 0, edges};
    const auto packed_out_offsets = core::PackedScalarColumn::encode(out_offsets, 4);
    const auto packed_in_offsets = core::PackedScalarColumn::encode(in_offsets, 4);
    const indexer::QueryGraph::Columns columns{
        .ids = core::PackedCowArray<std::uint64_t>::adopt_packed_segments(
            std::array{core::PackedScalarColumn::adopt(packed_ids, 8)}, {}),
        .ref_files = core::PackedCowArray<std::uint32_t>::adopt_packed_segments(
            std::array{core::PackedScalarColumn::adopt(packed_files, 4)}, {}),
        .ref_rows = core::PackedCowArray<std::uint32_t>::adopt_packed_segments(
            std::array{core::PackedScalarColumn::adopt(packed_rows, 4)}, {}),
        .out = core::PackedScalarColumn::adopt(packed_out_offsets, 4),
        .in = core::PackedScalarColumn::adopt(packed_in_offsets, 4),
        .out_edges = indexer::QueryEdges::adopt(out),
        .in_edges = indexer::QueryEdges::adopt(in),
    };
    indexer::QueryGraph graph;
    const Counted adopted = count([&] { graph = indexer::QueryGraph::adopt(columns, {}); });
    EXPECT_EQ(graph.id(0), 1U);
    EXPECT_EQ(graph.ref(0).file, 4U);
    EXPECT_EQ(graph.ref(0).row, indexer::kNoIndex);
    EXPECT_EQ(graph.ref(1).row, 6U);
    EXPECT_EQ(graph.out(0).size(), edges);
    EXPECT_EQ(graph.in(1)[edges - 1].candidates, edges - 1);
    // The node-id lookup needs one page. Expanding either edge array
    // would allocate 256 KiB regardless of the two-node graph.
    EXPECT_LT(adopted.bytes, 32U * 1024);

    auto edited = graph;
    edited.set_ref(0, {7, 27});
    edited.set_out(0, {});
    EXPECT_EQ(edited.ref(0).row, 27U);
    EXPECT_TRUE(edited.out(0).empty());
    EXPECT_EQ(graph.ref(0).row, indexer::kNoIndex);
    EXPECT_EQ(graph.out(0).size(), edges);
}

} // namespace
} // namespace ulsp::test
