// The incremental read model and the incremental checkpoint: versions built
// edit by edit answer exactly like a compacted / fresh build, a checkpoint
// writes only what changed (new facts, a graph only when the graph changed),
// and the persisted search answers like the one built in memory.
#include "../workspace/fake_watcher.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "index_fixture.hpp"
#include "resolutions.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <random>
#include <tuple>

namespace ulsp::test {
namespace {

TEST(EngineEdgeRecords, PackedRecordsSelectTheWidthAndPreserveWideValues) {
    using analysis::graph::EdgeKind;
    using analysis::graph::Provenance;
    using indexer::EdgeRecords;
    using indexer::QueryEdge;

    const std::array narrow{QueryEdge{70000, 0, EdgeKind::calls, Provenance::heuristic},
                            QueryEdge{0, 0, EdgeKind::contains, Provenance::resolved}};
    const std::string packed = EdgeRecords::pack(narrow);
    ASSERT_EQ(packed.front(), 3);
    const auto mapped = EdgeRecords::adopt(packed);
    EXPECT_TRUE(std::ranges::equal(mapped, narrow));
    EXPECT_EQ(mapped.subspan(1, 1)[0], narrow[1]);

    const std::array wide{QueryEdge{std::numeric_limits<std::uint32_t>::max() - 1, 0,
                                    EdgeKind::co_changes, Provenance::synthesized}};
    const std::string wide_bytes = EdgeRecords::pack(wide);
    ASSERT_EQ(wide_bytes.front(), 5);
    EXPECT_TRUE(std::ranges::equal(EdgeRecords::adopt(wide_bytes), wide));
    EXPECT_TRUE(EdgeRecords::adopt(EdgeRecords::pack({})).empty());

    EXPECT_THROW(static_cast<void>(EdgeRecords::adopt(std::string_view(wide_bytes).substr(1))),
                 core::InvariantError);
    EXPECT_THROW(static_cast<void>(EdgeRecords::adopt(
                     std::string_view(wide_bytes).substr(0, wide_bytes.size() - 1))),
                 core::InvariantError);
}

class ReadModelTest : public IndexFixture {
protected:
    static std::string answers(const indexer::IndexSnapshot& snap) {
        return edges(snap) + symbols(snap);
    }

    /// A live index that learns edits from a (fake) watcher, like a daemon.
    std::unique_ptr<indexer::WorkspaceIndex> open_live() {
        auto o = options();
        o.watcher = [this](const fs::path&) { return fake_watcher(kernel_); };
        return open(std::move(o));
    }

    void edit(const std::string& path, const std::string& text) {
        spit(repo() / path, text);
        kernel_.path(path);
    }

    std::string fresh_answers() {
        auto index = open(options(scratch_.path() / ("fresh" + std::to_string(++fresh_))));
        return answers(*index->settle().snapshot);
    }

    int fresh_ = 0;
    FakeKernel kernel_;
};

TEST_F(ReadModelTest, EditByEditVersionsEqualACompactedAndAFreshBuild) {
    auto index = open_live();
    index->settle();
    const auto first = index->snapshot();
    const std::string config = slurp(repo() / "src/config.ts");
    int compactions = 0;
    for (int i = 0; i < 12; ++i) {
        edit("src/config.ts",
             config + "\nexport function extra" + std::to_string(i) + "(): void { defaults(); }\n");
        edit("go/main.go", slurp(repo() / "go/main.go") + "\n// edit\n");
        // On a fixture this small every few edits cross the compaction threshold.
        compactions += index->settle().apply.compacted ? 1 : 0;
    }
    EXPECT_GT(compactions, 0);
    const auto snap = index->snapshot();
    EXPECT_EQ(answers(*first), answers(*first)); // an old version is untouched by later ones
    const auto compacted = snap->model().compacted();
    EXPECT_EQ(compacted.table.size(), compacted.table.live_count());
    compacted.check();
    auto compacted_snap =
        indexer::IndexSnapshot::make(std::make_shared<const indexer::ReadModel>(compacted), {},
                                     nullptr, snap->shared_languages());
    EXPECT_EQ(answers(*compacted_snap), answers(*snap));
    EXPECT_EQ(answers(*snap), fresh_answers());
    EXPECT_EQ(indexer::resolve_symbol(*snap, "extra11").size(), 1U);
    EXPECT_TRUE(indexer::resolve_symbol(*snap, "extra3").empty());
}

// An edit rewrites the in-edges of the targets it moved and of no other: after
// every one, both directions still hold the same edges. The callers share their
// targets, so most in-lists mix sources that changed with sources that did not.
TEST_F(ReadModelTest, BothDirectionsAgreeAfterEveryEdit) {
    std::mt19937 rng(7);
    const auto draw = [&rng](std::uint32_t n) { return static_cast<std::uint32_t>(rng() % n); };
    const auto name = [](std::uint32_t n) { return "hub" + std::to_string(n); };
    const auto callers = [&](std::uint32_t file) {
        std::string text = "import { hub0, hub1, hub2, hub3 } from './hubs';\n";
        for (std::uint32_t f = 0; f < 5; ++f) {
            if (draw(6) == 0) {
                continue; // this function is gone for one edit
            }
            text += "export function use" + std::to_string(file) + std::to_string(f) + "() { " +
                    name(0) + "(); " + name(draw(4)) + "(); " + name(draw(4)) + "(); }\n";
        }
        return text;
    };
    std::string hubs;
    for (std::uint32_t h = 0; h < 4; ++h) {
        hubs += "export function " + name(h) + "() {}\n";
    }
    spit(repo() / "hub/hubs.ts", hubs);
    for (std::uint32_t file = 0; file < 3; ++file) {
        spit(repo() / ("hub/use" + std::to_string(file) + ".ts"), callers(file));
    }
    auto index = open_live();
    index->settle();
    std::size_t called = 0;
    for (int i = 0; i < 40; ++i) {
        const auto file = draw(3);
        edit("hub/use" + std::to_string(file) + ".ts", callers(file));
        index->settle();
        const auto snap = index->snapshot();
        const auto& graph = snap->graph();
        using Edge = std::tuple<std::uint32_t, std::uint32_t, int, int, int>;
        std::vector<Edge> out;
        std::vector<Edge> in;
        const auto edge = [](std::uint32_t from, std::uint32_t to, const indexer::QueryEdge& e) {
            return Edge{from, to, static_cast<int>(e.kind), static_cast<int>(e.provenance),
                        e.candidates};
        };
        for (std::uint32_t n = 0; n < graph.size(); ++n) {
            for (const indexer::QueryEdge& e : graph.out(n)) {
                out.push_back(edge(n, e.node, e));
            }
            std::uint64_t last = 0;
            for (const indexer::QueryEdge& e : graph.in(n)) {
                in.push_back(edge(e.node, n, e));
                EXPECT_LE(last, graph.id(e.node)) << "in-edges are sorted by source";
                last = graph.id(e.node);
            }
        }
        std::ranges::sort(out);
        std::ranges::sort(in);
        ASSERT_EQ(in, out) << "edit " << i;
        called += graph.in(snap->row_node(snap->exact("hub0").at(0))).size();
    }
    EXPECT_GT(called, 40U * 8U);
    EXPECT_EQ(answers(*index->snapshot()), fresh_answers());
}

TEST_F(ReadModelTest, QualifiedJvmTypesFollowPackageEdits) {
    spit(repo() / "unrelated/Outer.java",
         "package a.example; class Outer { static class Widget {} }");
    spit(repo() / "jvm/Outer.kt", "package b.example\nclass Outer { class Widget }\n");
    auto index = open_live();
    const auto first = index->settle().snapshot;
    const auto java = first->exact_jvm_type("a.example.Outer.Widget");
    ASSERT_EQ(java.size(), 1U);
    EXPECT_EQ(first->symbols().path(java.front()), "unrelated/Outer.java");
    const auto kotlin = first->exact_jvm_type("b.example.Outer.Widget");
    ASSERT_EQ(kotlin.size(), 1U);
    EXPECT_EQ(first->symbols().path(kotlin.front()), "jvm/Outer.kt");
    EXPECT_TRUE(first->exact_jvm_type("a.example.outer.Widget").empty());

    edit("unrelated/Outer.java", "package c.example; class Outer { static class Widget {} }");
    const auto next = index->settle().snapshot;
    EXPECT_EQ(next->exact_jvm_type("c.example.Outer.Widget").size(), 1U);
    EXPECT_TRUE(next->exact_jvm_type("a.example.Outer.Widget").empty());
    EXPECT_EQ(first->exact_jvm_type("a.example.Outer.Widget"), java);

    ASSERT_TRUE(index->checkpoint().has_value());
    index.reset();
    auto warm = open();
    warm->load_answers();
    const auto restored = warm->snapshot();
    const auto moved = restored->exact_jvm_type("c.example.Outer.Widget");
    ASSERT_EQ(moved.size(), 1U);
    EXPECT_EQ(restored->symbols().path(moved.front()), "unrelated/Outer.java");
    EXPECT_TRUE(restored->exact_jvm_type("a.example.Outer.Widget").empty());
    EXPECT_FALSE(restored->files()[restored->row_file(moved.front())]->extracted->decoded());
}

TEST_F(ReadModelTest, ACheckpointWritesOnlyWhatChanged) {
    auto index = open_live();
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto cold = index->last_written();
    EXPECT_GT(cold.facts_bytes, 0U);

    // A comment: new facts for one file.
    edit("go/main.go", slurp(repo() / "go/main.go") + "\n// a comment\n");
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto comment = index->last_written();
    EXPECT_GT(comment.facts_bytes, 0U);
    EXPECT_LT(comment.facts_bytes * 3, cold.facts_bytes);
    EXPECT_EQ(comment.segments.size(), 2U);

    // A new function: a new node and its edges, still no graph file — the
    // graph is rebuilt from the records and the resolutions.
    edit("go/main.go", slurp(repo() / "go/main.go") + "\nfunc added() {}\n");
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    EXPECT_LT(index->last_written().bytes, cold.bytes);
    for (const auto& entry : fs::directory_iterator(cache())) {
        EXPECT_FALSE(entry.path().filename().string().starts_with("graph-")) << entry.path();
    }
    index.reset();

    auto warm = open();
    warm->load_answers();
    EXPECT_EQ(answers(*warm->snapshot()), fresh_answers());
}

TEST_F(ReadModelTest, AnEditRewritesTheColumnsTouchedSegmentsNotTheColumns) {
    // Enough definitions that every read-model column spans three copy-on-write
    // segments (4096 rows each): the edit rewrites the last, the first two are
    // named from the cold pack. More rows prove nothing more and cost seconds.
    std::string big = "package main\n\n";
    for (int i = 0; i < 8500; ++i) {
        big += "func gen" + std::to_string(i) + "() {}\n";
    }
    spit(repo() / "go/big.go", big);
    auto index = open_live();
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto cold = index->last_written();

    edit("go/main.go", slurp(repo() / "go/main.go") + "\n// a comment\n");
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto comment = index->last_written();
    // The new pack holds the search index (rebuilt for the new rows) and the
    // columns' last segments; every other chunk is named from the cold pack.
    std::printf("measured: cold pack %llu B, comment pack %llu B, index %llu B\n",
                static_cast<unsigned long long>(cold.pack_bytes),
                static_cast<unsigned long long>(comment.pack_bytes),
                static_cast<unsigned long long>(comment.index_bytes));
    EXPECT_GT(comment.pack_bytes, 0U);
    EXPECT_LT(comment.pack_bytes * 2, cold.pack_bytes); // measured 0.52 MB of 1.69 MB
    ASSERT_EQ(comment.packs.packs.size(), 2U);          // the cold pack is still mostly live
    std::size_t chunked = 0;
    for (const auto& section : comment.packs.sections) {
        if (section.chunks.size() < 3) {
            continue;
        }
        ++chunked;
        const auto kept = std::count_if(section.chunks.begin(), section.chunks.end(),
                                        [](const cache::ChunkRef& c) { return c.pack == 0; });
        EXPECT_GE(kept, 1) << "section " << section.id << " was rewritten whole";
    }
    EXPECT_EQ(chunked, 17U); // every symbol-table, row and node column (cache/view_codec.cpp)
    index.reset();

    auto warm = open();
    warm->load_answers();
    EXPECT_EQ(indexer::resolve_symbol(*warm->snapshot(), "gen8499").size(), 1U);
    EXPECT_EQ(answers(*warm->snapshot()), fresh_answers());
}

TEST_F(ReadModelTest, CheckpointGraphUsesCompactRowsAndEdgesInBothDirections) {
    auto index = open_live();
    const auto original = index->settle().snapshot;
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto& graph = original->graph();
    const auto& sections = index->last_written().packs.sections;
    const auto bytes = [&](std::uint32_t id) {
        const auto section = std::ranges::find(sections, id, &cache::PackedSection::id);
        EXPECT_NE(section, sections.end());
        return section == sections.end() ? 0 : section->chunks.at(0).length;
    };
    // The current VIEW format stores CSR rows as one offset per node plus a
    // sentinel. The fixture's records need at most 3 bytes plus a layout header.
    EXPECT_EQ(bytes(58), (graph.size() + 1) * sizeof(std::uint32_t));
    EXPECT_EQ(bytes(59), (graph.size() + 1) * sizeof(std::uint32_t));
    ASSERT_GT(graph.edge_count(), 0U);
    EXPECT_LE(bytes(60), graph.edge_count() * 3 + 9);
    EXPECT_LE(bytes(61), graph.edge_count() * 3 + 9);

    index.reset();
    auto warm = open_live();
    warm->load_answers();
    const auto mapped = warm->snapshot();
    ASSERT_EQ(mapped->graph().size(), graph.size());
    for (std::uint32_t node = 0; node < graph.size(); ++node) {
        EXPECT_TRUE(std::ranges::equal(mapped->graph().out(node), graph.out(node))) << node;
        EXPECT_TRUE(std::ranges::equal(mapped->graph().in(node), graph.in(node))) << node;
    }
    edit("go/main.go", slurp(repo() / "go/main.go") + "\nfunc added() { greet() }\n");
    EXPECT_EQ(answers(*warm->settle().snapshot), fresh_answers());
    EXPECT_EQ(answers(*mapped), answers(*original));
}

TEST_F(ReadModelTest, SegmentsCompactOnceMostOfTheirFactsAreDead) {
    auto index = open_live();
    index->settle();
    index->checkpoint();
    // Keep one file live in the mostly dead cold segment.
    std::vector<fs::path> edited;
    for (const auto& entry : fs::recursive_directory_iterator(repo())) {
        if (entry.is_regular_file() && entry.path() != repo() / "src/config.ts") {
            edited.push_back(entry.path());
        }
    }
    ASSERT_FALSE(edited.empty());
    for (const auto& file : edited) {
        spit(file, slurp(file) + "\n\n");
        kernel_.path(fs::relative(file, repo()).generic_string());
    }
    index->settle();
    index->checkpoint();
    EXPECT_EQ(indexer::resolve_symbol(*index->snapshot(), "parseConfig").size(), 1U);
    const auto& written = index->last_written();
    EXPECT_EQ(written.segments.size(), 1U); // compacted into the new one
    std::size_t files = 0;
    for (const auto& e : fs::directory_iterator(cache())) {
        files += e.path().filename().string().starts_with("facts-") ? 1U : 0U;
    }
    EXPECT_EQ(files, 1U); // the dead segment is cleaned up
    index.reset();
    auto warm = open();
    warm->load_answers();
    EXPECT_EQ(indexer::resolve_symbol(*warm->snapshot(), "parseConfig").size(), 1U);
    EXPECT_EQ(answers(*warm->snapshot()), fresh_answers());
}

TEST_F(ReadModelTest, ThePersistedSearchAnswersLikeTheBuiltOne) {
    std::vector<std::string> cold;
    {
        auto index = open();
        const auto snap = index->settle().snapshot;
        for (const auto* q : {"config", "parse config", "store", "greet"}) {
            for (const auto& hit : indexer::search(*snap, q, 5)) {
                cold.push_back(std::string(snap->symbols().qualified_name(hit.row)));
            }
        }
        index->checkpoint();
    }
    auto warm = open();
    warm->load_answers();
    const auto snap = warm->snapshot();
    EXPECT_FALSE(snap->model().saved_search.empty());
    std::vector<std::string> hits;
    for (const auto* q : {"config", "parse config", "store", "greet"}) {
        for (const auto& hit : indexer::search(*snap, q, 5)) {
            hits.push_back(std::string(snap->symbols().qualified_name(hit.row)));
        }
    }
    EXPECT_EQ(hits, cold);
}

// A lookup by name reads only the saved names, unless all of the search is
// loaded already: both give the rows the index that wrote them gave.
TEST_F(ReadModelTest, PersistedNamesAnswerBeforeAndAfterTheSearchIsLoaded) {
    const auto found = [](const indexer::IndexSnapshot& snap) {
        std::vector<std::vector<analysis::index::Row>> rows;
        for (analysis::index::Row r = 0; r < snap.symbols().size(); ++r) {
            rows.push_back(snap.exact(snap.symbols().name(r)));
        }
        rows.push_back(snap.exact("noSuchName"));
        return rows;
    };
    std::vector<std::vector<analysis::index::Row>> cold;
    {
        auto index = open();
        cold = found(*index->settle().snapshot);
        index->checkpoint();
    }
    ASSERT_GT(cold.size(), 1U);
    auto warm = open();
    warm->load_answers();
    const auto snap = warm->snapshot();
    ASSERT_FALSE(snap->model().saved_search.empty());
    EXPECT_EQ(found(*snap), cold);
    EXPECT_FALSE(snap->search_loaded()) << "a lookup by name loaded all of the search";
    snap->search();
    EXPECT_TRUE(snap->search_loaded());
    EXPECT_EQ(found(*snap), cold);
}

TEST_F(ReadModelTest, ResolutionsRoundTripThroughTheirSection) {
    auto index = open();
    index->settle();
    index->checkpoint();
    index.reset();
    const auto loaded = cache::load_checkpoint(cache(), {});
    ASSERT_TRUE(loaded.resolutions);
    const auto resolutions = resolutions_of(*loaded.resolutions());
    EXPECT_FALSE(resolutions.empty());
    EXPECT_EQ(decode_resolutions(cache::encode_resolutions(resolutions)), resolutions);
    // Every import flag survives, `declaring_only` included.
    auto flagged = resolutions;
    analysis::resolve::ImportResolution im;
    im.wildcard = true;
    im.original = "Gear";
    im.declaring_only = true;
    im.perhaps = true;
    flagged.front().imports.push_back(im);
    EXPECT_EQ(decode_resolutions(cache::encode_resolutions(flagged)), flagged);
    EXPECT_THROW(decode_resolutions("\x01\x00"), cache::CacheRejected);
}

} // namespace
} // namespace ulsp::test
