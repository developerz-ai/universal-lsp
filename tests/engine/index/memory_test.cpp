// Memory regression guard (docs/engine/performance.md, deterministic
// counters): heap bytes allocated by each phase of a warm start on the
// polyglot fixture, counted by replacing the global allocator in this binary.
// Pinned with headroom; a change that adds a copy of the facts, rebuilds the
// read model on load, or decodes what a warm query does not need fails here
// long before it shows up as RSS on a big repository.
//
// To re-pin after a deliberate change: run the test, read the measured
// numbers from its output, update the budgets below and say why in the PR.
#include "engine/index/export.hpp"
#include "engine/render/answers.hpp"
#include "index_fixture.hpp"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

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
    // 128'031, and 148'156 with what 1.0 keeps of a file.
    EXPECT_LT(live.bytes, 152'000U);
#else
    EXPECT_LT(answers.bytes, 342'000U); // measured 303'323 (gcc 13, dev): bodies behind pointers
    // Surfaces only, no references: 81'372, and 92'251 with what 1.0 keeps of a file.
    EXPECT_LT(live.bytes, 94'000U);
#endif
    EXPECT_LT(save.bytes, 2'150'000U);       // measured 1'867'018
    EXPECT_LT(checkpoint.bytes, 2'150'000U); // measured 1'868'301, most of it the search index
}

// A cold repository is integrated a chunk at a time. What a chunk costs is its own
// files, never the backlog beside it: else the whole is quadratic in the files.
TEST_F(MemoryTest, AChunkCostsTheSameHoweverManyFilesWait) {
    // One worker: a parser is built once per thread (parse/parser_pool.cpp), and with
    // two the measured chunk may be the first job of the one the warm-up never used.
    core::BackgroundPool one_thread{1};
    const auto one_file_beside = [this, &one_thread](int waiting) {
        fs::remove_all(repo());
        for (int i = 0; i < waiting; ++i) {
            spit(repo() / ("src/a_long_enough_directory_name/file_" + std::to_string(i) + ".ts"),
                 "export const value = 1;\n");
        }
        auto o = options();
        o.cache_dir.reset();
        o.pool = &one_thread;
        auto index = open(std::move(o));
        index->reconcile();
        const auto integrate = [&](int i) {
            index->integrate_first(
                {"src/a_long_enough_directory_name/file_" + std::to_string(i) + ".ts"});
        };
        integrate(0); // the first one takes in what the walk found
        return count([&] { integrate(1); }).bytes;
    };
    (void)one_file_beside(10); // what this process builds once: the grammar's queries
    const auto few = one_file_beside(100);
    const auto many = one_file_beside(2100);
    std::printf("measured: one file beside 100 waiting %llu B, beside 2100 %llu B\n",
                static_cast<unsigned long long>(few), static_cast<unsigned long long>(many));
    EXPECT_LT(many, few + 2000); // a byte a file would already be more than a counter
}

// The docs of a file are read for all its definitions at once. Asked for them again by each
// definition, an answer about a generated file of 20,000 would build 400 million strings.
TEST_F(MemoryTest, WhatShowsManyDefinitionsOfAFileReadsItsDocsOnce) {
    const auto shown = [&](int functions) {
        fs::remove_all(repo());
        std::string text;
        for (int i = 0; i < functions; ++i) {
            text += "def f" + std::to_string(i) + "():\n    \"\"\"Does it.\"\"\"\n    pass\n\n\n";
        }
        spit(repo() / "generated.py", text);
        const auto index = open(options(scratch_.path() / std::to_string(functions)));
        const auto snap = index->settle().snapshot;
        std::vector<indexer::Row> rows;
        for (const auto row : snap->rows_of_file(0)) {
            rows.push_back(row);
        }
        EXPECT_EQ(rows.size(), static_cast<std::size_t>(functions));
        std::ostringstream scip;
        const Counted exported = count([&] { indexer::export_scip(*snap, repo(), scip); });
        EXPECT_NE(scip.str().find("Does it."), std::string::npos);
        rpc::MutDoc doc;
        std::string text_of_all;
        const Counted answered = count([&] {
            text_of_all = render::symbols(*snap, repo(), "f", rows, rows.size(),
                                          {.doc = doc, .data = doc.object()}, nullptr)
                              .text;
        });
        EXPECT_NE(text_of_all.find("  doc: Does it."), std::string::npos);
        return std::pair(exported, answered);
    };
    const auto [exported, answered] = shown(200);
    const auto [exported_ten_times, answered_ten_times] = shown(2000);
    const auto print = [](const char* what, const Counted& few, const Counted& many) {
        std::printf(
            "measured: %s of 200 definitions %llu B in %llu calls, of 2000 %llu B in %llu\n", what,
            static_cast<unsigned long long>(few.bytes), static_cast<unsigned long long>(few.calls),
            static_cast<unsigned long long>(many.bytes),
            static_cast<unsigned long long>(many.calls));
    };
    print("an export", exported, exported_ten_times);
    print("an answer", answered, answered_ten_times);
    EXPECT_LE(exported_ten_times.bytes, 15 * exported.bytes);
    EXPECT_LE(answered_ten_times.bytes, 15 * answered.bytes);
}

// 256 functions that use a name with 256 definitions: 65536 edges each way, over 512
// records and one candidate set. Adopting them allocates for neither, and reading one node
// for that node only.
TEST(EngineQueryGraphMemory, AdoptedEdgesStayMappedAndCandidateSetsShared) {
    constexpr std::uint32_t half = 256;
    std::vector<std::uint32_t> ids(2 * half);
    std::iota(ids.begin(), ids.end(), 1);
    const std::vector<std::uint32_t> files(ids.size(), indexer::QueryGraph::file_bit);
    const std::vector<std::uint32_t> names(ids.size());
    indexer::CandidateSetWriter sets(names);
    std::vector<indexer::QueryEdge> targets;
    for (std::uint32_t t = half; t < 2 * half; ++t) {
        targets.push_back({t, half, analysis::graph::EdgeKind::calls_candidate,
                           analysis::graph::Provenance::heuristic});
    }
    std::vector<indexer::QueryEdge> named;
    std::vector<std::uint32_t> out(1);
    std::vector<std::uint32_t> in(1);
    for (std::uint32_t v = 0; v < 2 * half; ++v) {
        if (v < half) {
            named.push_back(sets.add(v, targets).at(0));
        }
        out.push_back(std::min(v + 1, half));
        in.push_back(v < half ? 0 : v + 1 - half);
    }
    const std::string records = indexer::EdgeRecords::pack(named);
    sets.number();
    const auto packed = sets.finish();
    const indexer::QueryGraph::Columns columns{
        .ids = core::CowArray<std::uint32_t>::adopt(ids, {}),
        .stands_for = core::CowArray<std::uint32_t>::adopt(files, {}),
        .row_file = {},
        .out = out,
        .in = in,
        .records = {indexer::EdgeRecords::adopt(records), indexer::EdgeRecords::adopt(records)},
        .sets = {.rows = packed.rows,
                 .members = {indexer::EdgeRecords::adopt(packed.members[0]),
                             indexer::EdgeRecords::adopt(packed.members[1])}},
    };
    indexer::QueryGraph graph;
    const Counted adopted = count([&] { graph = indexer::QueryGraph::adopt(columns, {}); });
    EXPECT_EQ(graph.edge_count(), std::size_t{half} * half);
    // The node-id lookup needs one page. Expanding either direction would allocate 512 KiB.
    EXPECT_LT(adopted.bytes, 48U * 1024);
    const Counted read = count([&] {
        EXPECT_EQ(graph.out(0).size(), half);
        EXPECT_EQ(graph.in(half)[half - 1],
                  (indexer::QueryEdge{half - 1, half, analysis::graph::EdgeKind::calls_candidate,
                                      analysis::graph::Provenance::heuristic}));
    });
    EXPECT_LT(read.bytes, 16U * 1024);
}

} // namespace
} // namespace ulsp::test
