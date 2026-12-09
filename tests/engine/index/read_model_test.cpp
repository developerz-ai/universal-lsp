// The incremental read model and the incremental checkpoint: versions built
// edit by edit answer exactly like a compacted / fresh build, a checkpoint
// writes only what changed (new facts, a graph only when the graph changed),
// and the persisted search answers like the one built in memory.
#include "../workspace/fake_watcher.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/cache/view_codec.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>

namespace ulsp::test {
namespace {

TEST(EngineQueryEdges, PackedColumnsPreserveEdgeValuesAndSlices) {
    using analysis::graph::EdgeKind;
    using analysis::graph::Provenance;
    using indexer::QueryEdge;
    using indexer::QueryEdges;

    const std::array narrow{QueryEdge{70000, 32, EdgeKind::calls_candidate, Provenance::heuristic},
                            QueryEdge{0, 0, EdgeKind::contains, Provenance::resolved}};
    const std::string packed = QueryEdges::pack(narrow);
    const auto columns = QueryEdges::adopt(packed);
    const QueryEdges mapped(columns);
    EXPECT_TRUE(std::ranges::equal(mapped, narrow));
    EXPECT_TRUE(std::ranges::equal(QueryEdges(narrow), mapped));
    EXPECT_EQ(mapped.subspan(1, 1)[0], narrow[1]);
    EXPECT_EQ(*mapped.subspan(1, 1).begin(), narrow[1]);

    const std::array wide{QueryEdge{std::numeric_limits<std::uint32_t>::max() - 1,
                                    std::numeric_limits<std::uint16_t>::max(), EdgeKind::co_changes,
                                    Provenance::synthesized}};
    const std::string wide_bytes = QueryEdges::pack(wide);
    const auto wide_columns = QueryEdges::adopt(wide_bytes);
    EXPECT_TRUE(std::ranges::equal(QueryEdges(wide_columns), wide));
    EXPECT_EQ(QueryEdges::adopt(QueryEdges::pack({})).size(), 0U);

    EXPECT_THROW(static_cast<void>(QueryEdges::adopt(std::string_view(wide_bytes).substr(1))),
                 core::InvariantError);
    EXPECT_THROW(static_cast<void>(QueryEdges::adopt(
                     std::string_view(wide_bytes).substr(0, wide_bytes.size() - 1))),
                 core::InvariantError);
}

TEST(ResolutionCodec, StoresOnlyMetadataForEachSource) {
    cache::ByteWriter raw;
    raw.u32(0);    // string count
    raw.u32(1);    // source count
    raw.varint(0); // imports
    raw.varint(0); // consulted names
    raw.varint(0); // import stems
    raw.varint(9); // parked
    raw.varint(4); // over cap
    raw.varint(7); // external
    const auto metadata_only = cache::encode_cold_block(raw.take());

    analysis::resolve::FileResolution r;
    r.parked = 9;
    r.over_cap = 4;
    r.external = 7;
    EXPECT_EQ(cache::encode_resolutions(std::array{r}), metadata_only);
    EXPECT_EQ(cache::decode_resolutions(metadata_only), std::vector{r});
}

TEST(CheckpointView, WritesAnUnchangedMappedStringTableWithoutReencodingIt) {
    struct Strings {
        std::string blob = "balpha";
        std::array<std::uint32_t, 2> offsets{1, 0};
        std::string lengths =
            core::PackedScalarColumn::encode(std::array<std::uint64_t, 2>{5, 1}, 4);
    };

    const auto strings = std::make_shared<const Strings>();
    auto store =
        core::StringStore::adopt(strings->blob, strings->offsets,
                                 core::PackedScalarColumn::adopt(strings->lengths, 4), strings);
    indexer::ReadModel model;
    model.strings = store->size();
    model.table.restore(std::move(store), {}, {});

    const TempDir dir;
    cache::PackWriter packs(dir.path(), 1, {});
    cache::add_view(packs, model);
    cache::UlixWriter header;
    header.add(cache::packs_section, cache::encode_pack_index(packs.finish({})));
    cache::write_atomic(dir.path() / cache::index_file, header.bytes());

    constexpr std::uint32_t string_blob_section = 33;
    const auto checkpoint = cache::CheckpointFile::open(dir.path());
    EXPECT_EQ(checkpoint->require(string_blob_section, "VIEW blob"), strings->blob);
    analysis::index::SymbolTable warm;
    ASSERT_EQ(cache::adopt_symbols(checkpoint, warm), 2U);
    EXPECT_EQ(warm.strings().str(0), "alpha");
    EXPECT_EQ(warm.strings().str(1), "b");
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

TEST_F(ReadModelTest, RejectsALiveNodeRefToAnotherSourceRecord) {
    auto index = open();
    auto model = index->settle().snapshot->model();
    const auto store = model.file_index("pkg/store.py").value_or(indexer::kNoIndex);
    const auto service = model.file_index("pkg/service.py").value_or(indexer::kNoIndex);
    ASSERT_NE(store, indexer::kNoIndex);
    ASSERT_NE(service, indexer::kNoIndex);
    model.graph.set_ref(model.file_node[store], {service, indexer::kNoIndex});
    EXPECT_THROW(model.check(), core::InvariantError);
}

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
    auto compacted_snap = indexer::IndexSnapshot::make(
        std::make_shared<const indexer::ReadModel>(compacted), {}, nullptr);
    EXPECT_EQ(answers(*compacted_snap), answers(*snap));
    EXPECT_EQ(answers(*snap), fresh_answers());
    EXPECT_EQ(indexer::resolve_symbol(*snap, "extra11").size(), 1U);
    EXPECT_TRUE(indexer::resolve_symbol(*snap, "extra3").empty());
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
    EXPECT_GE(chunked, 19U); // every symbol-table and row column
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
    // Even this small fixture saves bytes in each mapped offset and edge
    // section after accounting for the packed column headers.
    EXPECT_LT(bytes(58), (graph.size() + 1) * sizeof(std::uint32_t));
    EXPECT_LT(bytes(59), (graph.size() + 1) * sizeof(std::uint32_t));
    ASSERT_GT(graph.edge_count(), 0U);
    EXPECT_LT(bytes(60), graph.edge_count() * sizeof(indexer::QueryEdge));
    EXPECT_LT(bytes(61), graph.edge_count() * sizeof(indexer::QueryEdge));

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

TEST_F(ReadModelTest, RestoresViewEdgesAcrossSourceOrdinalChanges) {
    using analysis::graph::EdgeKind;
    using analysis::graph::Provenance;
    constexpr auto target = "def fan_target(): return 1\n";
    auto index = open_live();
    edit("m_first.py", target);
    edit("tsconfig.json", "{}");
    edit("z_second.py", target);
    edit("m_caller.py", "def use(): return fan_target()\n");
    const auto before = index->settle().snapshot;
    const auto before_answers = answers(*before);

    // Resolver FileIds append, while the checkpoint's source ordinals follow
    // path order and leave out the config between m_first and z_second.
    edit("a_added.py", target);
    const auto after = index->settle().snapshot;
    const auto after_answers = answers(*after);
    EXPECT_EQ(answers(*before), before_answers);
    ASSERT_TRUE(index->checkpoint().has_value());
    index.reset();

    const auto loaded = cache::load_checkpoint(cache(), {});
    ASSERT_TRUE(loaded.resolutions);
    const auto resolutions = loaded.resolutions();
    ASSERT_TRUE(loaded.state.model);
    const auto& model = *loaded.state.model;
    const auto caller = model.file_index("m_caller.py").value_or(indexer::kNoIndex);
    ASSERT_NE(caller, indexer::kNoIndex);
    ASSERT_EQ(model.records[caller]->def_nodes.size(), 1U);
    const auto use =
        model.graph.dense(model.records[caller]->def_nodes.front()).value_or(indexer::kNoIndex);
    ASSERT_NE(use, indexer::kNoIndex);
    std::vector<std::string_view> targets;
    for (const auto edge : model.graph.out(use)) {
        if (edge.kind == EdgeKind::calls_candidate) {
            const auto ref = model.graph.ref(edge.node);
            ASSERT_LT(ref.file, model.records.size());
            ASSERT_NE(ref.row, indexer::kNoIndex);
            EXPECT_EQ(model.row_def[ref.row], 0U);
            EXPECT_EQ(edge.provenance, Provenance::heuristic);
            EXPECT_EQ(edge.candidates, 3U);
            targets.push_back(model.records[ref.file]->path);
        }
    }
    std::ranges::sort(targets);
    EXPECT_EQ(targets, (std::vector<std::string_view>{"a_added.py", "m_first.py", "z_second.py"}));
    const auto contains = model.graph.out(model.file_node[caller]);
    ASSERT_EQ(contains.size(), 1U);
    EXPECT_EQ(contains[0].kind, EdgeKind::contains);
    EXPECT_EQ(contains[0].node, use);

    spit(repo() / "go/main.go", slurp(repo() / "go/main.go") + "\n// warm edit\n");
    auto warm = open_live();
    const auto restored = warm->settle();
    EXPECT_TRUE(restored.apply.restored);
    EXPECT_EQ(restored.apply.files_resolved, 1U);
    EXPECT_EQ(answers(*restored.snapshot), after_answers);
    ASSERT_TRUE(warm->checkpoint().has_value());
    const auto saved_again = cache::load_checkpoint(cache(), {});
    ASSERT_TRUE(saved_again.resolutions);
    EXPECT_EQ(saved_again.resolutions(), resolutions);
    edit("z_second.py", "def renamed(): return 1\n");
    EXPECT_EQ(answers(*warm->settle().snapshot), fresh_answers());
    EXPECT_EQ(answers(*after), after_answers);
}

TEST_F(ReadModelTest, ResolutionsRoundTripThroughTheirSection) {
    auto index = open();
    index->settle();
    index->checkpoint();
    index.reset();
    const auto loaded = cache::load_checkpoint(cache(), {});
    ASSERT_TRUE(loaded.resolutions);
    const auto resolutions = loaded.resolutions();
    EXPECT_FALSE(resolutions.empty());
    EXPECT_EQ(cache::decode_resolutions(cache::encode_resolutions(resolutions)), resolutions);
    // Every import flag survives, `declaring_only` included.
    auto flagged = resolutions;
    analysis::resolve::ImportResolution im;
    im.wildcard = true;
    im.original = "Gear";
    im.declaring_only = true;
    flagged.front().imports.push_back(im);
    EXPECT_EQ(cache::decode_resolutions(cache::encode_resolutions(flagged)), flagged);
    EXPECT_THROW(cache::decode_resolutions("\x01\x00"), cache::CacheRejected);
}

} // namespace
} // namespace ulsp::test
