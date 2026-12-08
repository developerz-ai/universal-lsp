// Exports (JSONL, GraphML, SCIP and its comparison, F11/F12) and the piped-in
// history (co-change, blame, folded profiles; F13/F14) over the polyglot
// fixture. The protobuf reader must refuse malformed input by name.
#include "engine/index/export.hpp"
#include "engine/index/history.hpp"
#include "engine/index/scip_import.hpp"
#include "engine/rpc/json.hpp"
#include "index/protobuf.hpp"
#include "index_fixture.hpp"

namespace ulsp::test {
namespace {

namespace proto = indexer::proto;

TEST(EngineProtobuf, RoundTripsVarintsBytesAndPackedInts) {
    proto::Writer w;
    w.varint(1, 300);
    w.bytes(2, "héllo");
    w.packed(3, {0, 1, -1, 2147483647});
    proto::Reader r(w.data());
    proto::Field f;
    ASSERT_TRUE(r.next(f));
    EXPECT_EQ(f.number, 1U);
    EXPECT_EQ(f.value, 300U);
    ASSERT_TRUE(r.next(f));
    EXPECT_EQ(f.bytes, "héllo");
    ASSERT_TRUE(r.next(f));
    EXPECT_EQ(proto::Reader::int32s(f), (std::vector<std::int32_t>{0, 1, -1, 2147483647}));
    EXPECT_FALSE(r.next(f));
}

TEST(EngineProtobuf, MalformedInputIsANamedError) {
    proto::Field f;
    for (const std::string_view bad : {std::string_view("\x12\x05"
                                                        "ab"),            // bytes overrun
                                       std::string_view("\x08\xff\xff"),  // truncated varint
                                       std::string_view("\x0b"),          // group wire type
                                       std::string_view("\x08\xff\xff\xff\xff\xff\xff\xff\xff"
                                                        "\xff\xff\x01")}) { // 11-byte varint
        proto::Reader r(bad);
        EXPECT_THROW(
            {
                while (r.next(f)) {
                }
            },
            proto::ProtobufError)
            << testing::PrintToString(std::string(bad));
    }
}

class ExportsHistory : public IndexFixture {
protected:
    void SetUp() override {
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::string handle(std::string_view name) const {
        const auto rows = indexer::resolve_symbol(*snap_, name);
        EXPECT_EQ(rows.size(), 1U) << name;
        return indexer::symbol_handle(*snap_, rows.front());
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(ExportsHistory, JsonlAndGraphmlListEveryNodeAndEdge) {
    std::ostringstream jsonl;
    const auto counts = indexer::export_jsonl(*snap_, jsonl);
    EXPECT_GT(counts.nodes, 10U);
    EXPECT_GT(counts.edges, 10U);
    std::size_t lines = 0;
    std::istringstream in(jsonl.str());
    for (std::string line; std::getline(in, line); ++lines) {
        EXPECT_NO_THROW(static_cast<void>(rpc::JsonDoc::parse(line))) << line;
    }
    EXPECT_EQ(lines, counts.nodes + counts.edges);
    EXPECT_NE(jsonl.str().find("\"name\":\"parseConfig\""), std::string::npos);

    std::ostringstream graphml;
    const auto g = indexer::export_graphml(*snap_, graphml);
    EXPECT_EQ(g.nodes, counts.nodes);
    EXPECT_EQ(g.edges, counts.edges);
    EXPECT_NE(graphml.str().find("<data key=\"name\">Store.get</data>"), std::string::npos);
    EXPECT_TRUE(graphml.str().ends_with("</graphml>\n"));

    std::ostringstream again;
    static_cast<void>(indexer::export_jsonl(*snap_, again));
    EXPECT_EQ(again.str(), jsonl.str()) << "deterministic";
}

TEST_F(ExportsHistory, ScipExportComparesCleanAgainstItself) {
    std::ostringstream scip;
    const auto counts = indexer::export_scip(*snap_, repo(), scip);
    EXPECT_GT(counts.nodes, 5U);
    EXPECT_NE(scip.str().find("ulsp . . . `src/config.ts`/parseConfig()."), std::string::npos);
    const auto rows = indexer::resolve_symbol(*snap_, "Store.get");
    EXPECT_EQ(indexer::scip_symbol(*snap_, rows.front()), "ulsp . . . `pkg/store.py`/Store#get().");

    const auto cmp = indexer::compare_scip(*snap_, scip.str());
    EXPECT_EQ(cmp.documents, counts.nodes);
    EXPECT_EQ(cmp.documents_indexed, cmp.documents);
    EXPECT_EQ(cmp.definitions_matched, cmp.definitions);
    EXPECT_GT(cmp.references, 0U);
    for (const auto& m : cmp.missing_examples) {
        ADD_FAILURE() << "missing: " << m;
    }
    EXPECT_EQ(cmp.missing, 0U);
    EXPECT_EQ(cmp.confirmed + cmp.settled, cmp.references);
    EXPECT_THROW(static_cast<void>(indexer::compare_scip(*snap_, "\x12\x7f")), core::Error);
}

TEST_F(ExportsHistory, CoChangeFromGitLog) {
    const auto log = indexer::parse_cochange("commit aaaaaaa\nAuthor: a\n\n    msg\n\n"
                                             "src/config.ts\nsrc/main.ts\nnot/indexed.c\n\n"
                                             "bbbbbbbbbb\n\nsrc/config.ts\r\ntest/config.test.ts\n"
                                             "src/main.ts\n\n"
                                             "commit ccccccc\n\nsrc/log.ts\n",
                                             *snap_);
    EXPECT_EQ(log.commits, 3U);
    EXPECT_EQ((log.pairs.at({"src/config.ts", "src/main.ts"})), 2U);
    EXPECT_EQ((log.pairs.at({"src/config.ts", "test/config.test.ts"})), 1U);
    EXPECT_EQ(log.pairs.size(), 3U);
    indexer::History::save(cache(), log);
    const auto h = indexer::History::load(cache());
    const auto with = h.cochanges("src/config.ts", 5);
    ASSERT_EQ(with.size(), 2U);
    EXPECT_EQ(with[0], (std::pair<std::string, std::uint32_t>{"src/main.ts", 2}));
    EXPECT_TRUE(h.cochanges("go/main.go", 5).empty());
}

TEST_F(ExportsHistory, BlameNamesTheNewestLineOfEachDefinition) {
    const std::string porcelain =
        "1111111111111111111111111111111111111111 1 6 1\nauthor Ann\nauthor-time 100\n"
        "filename repo-root/pkg/store.py\n\tdef open_store():\n"
        "2222222222222222222222222222222222222222 2 7 1\nauthor Bob\nauthor-time 200\n"
        "filename repo-root/pkg/store.py\n\t    return Store()\n";
    const auto blame = indexer::parse_blame(porcelain, *snap_);
    ASSERT_EQ(blame.size(), 1U);
    EXPECT_EQ(blame[0].name, "open_store");
    EXPECT_EQ(blame[0].author, "Bob");
    EXPECT_EQ(blame[0].time, 200);
    indexer::History::save(cache(), blame);
    const auto history = indexer::History::load(cache());
    const auto* b = history.blame(handle("open_store"));
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->commit, "2222222222222222222222222222222222222222");
}

TEST_F(ExportsHistory, FoldedProfilesCountSelfAndTotalPerDefinition) {
    const auto profile = indexer::parse_folded("main;serve;open_store 30\n"
                                               "main;serve 10\n"
                                               "main;libc_read 5\n"
                                               "serve (pkg/service.py:5);Store.get 7\n"
                                               "garbage line\n",
                                               *snap_);
    EXPECT_EQ(profile.samples, 52U);
    EXPECT_EQ(profile.unmapped, 5U) << "libc_read is not in the workspace";
    ASSERT_FALSE(profile.rows.empty());
    EXPECT_EQ(profile.rows[0].name, "serve");
    EXPECT_EQ(profile.rows[0].total, 47U);
    EXPECT_EQ(profile.rows[0].self, 10U);
    indexer::History::save(cache(), profile);
    const auto h = indexer::History::load(cache());
    EXPECT_EQ(h.hottest(1), std::vector<std::string>{handle("serve")});
    ASSERT_NE(h.samples(handle("open_store")), nullptr);
    EXPECT_EQ(h.samples(handle("open_store"))->self, 30U);
}

TEST_F(ExportsHistory, ACorruptHistoryFileNamesTheIngestThatRewritesIt) {
    spit(cache() / "history" / "samples.tsv", "not\ta\trow\n");
    try {
        static_cast<void>(indexer::History::load(cache()));
        FAIL() << "expected ConfigError";
    } catch (const core::ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("ulsp ingest-profile"), std::string::npos);
    }
    EXPECT_TRUE(indexer::History::load(scratch_.path() / "nowhere").empty());
}

} // namespace
} // namespace ulsp::test
