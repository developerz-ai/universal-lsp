// A cache every checksum of which is right and no entry of which decodes
// (docs/engine/cache.md, "Invalidation"). Its entries decode lazily, so the index
// is open and answering when the first one fails: inside a commit, or in a query
// on another thread. Either way the workspace is rebuilt from source, once.
#include "damaged_cache.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/stored_resolutions.hpp"
#include "index_fixture.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class DamagedCacheTest : public IndexFixture {
protected:
    /// Indexes the fixture into `dir`, then damages what it wrote.
    void damaged_checkpoint(const fs::path& dir) {
        open(options(dir))->settle(); // checkpoints as it closes
        ASSERT_GT(damage_facts(dir), 0U);
    }

    void expect_fresh(const indexer::IndexSnapshot& snap) {
        auto fresh = open(options(scratch_.path() / "fresh"));
        const auto wanted = fresh->settle().snapshot;
        EXPECT_EQ(symbols(snap), symbols(*wanted));
        EXPECT_EQ(edges(snap), edges(*wanted));
    }

    /// The place of pkg/store.py among the source files.
    static analysis::resolve::FileId source_ordinal(const indexer::ReadModel& model) {
        analysis::resolve::FileId file = 0;
        for (const auto& record : model.records()) {
            if (record->path == "pkg/store.py") {
                break;
            }
            file += record->is_config() ? 0U : 1U;
        }
        return file;
    }

    static bool rejected(const std::function<void()>& read) {
        try {
            read();
        } catch (const cache::CacheRejected&) {
            return true;
        }
        return false;
    }

    /// `section` (RESOLVE) with one byte of what it has of `file` changed: nothing is wrong
    /// with it until that is read. Null when no byte is like that.
    static std::shared_ptr<const std::string> damaged_part(const std::string& section,
                                                           analysis::resolve::FileId file) {
        std::string scratch;
        const std::string bytes(cache::decode_cold_block(section, scratch));
        const std::string part(
            cache::StoredResolutions(section, std::make_shared<int>()).body(file));
        for (std::size_t i = 0; i < part.size(); ++i) {
            auto changed = bytes;
            changed.at(bytes.find(part) + i) = '\x7f';
            const auto out = std::make_shared<const std::string>(cache::encode_cold_block(changed));
            std::unique_ptr<const cache::StoredResolutions> opened;
            const auto open = [&] {
                opened = std::make_unique<const cache::StoredResolutions>(*out, out);
            };
            if (!rejected(open) && rejected([&] { (void)opened->resolution(file); })) {
                return out;
            }
        }
        return nullptr;
    }

    static void read_every_file(const indexer::IndexSnapshot& snap) {
        for (const auto& record : snap.files()) {
            if (!record->is_config()) {
                (void)record->extracted->facts();
            }
        }
    }
};

TEST_F(DamagedCacheTest, AnEditMeetsItAndTheWorkspaceIsIndexedFromSource) {
    damaged_checkpoint(cache());
    {
        auto index = open();
        index->load_answers();
        ASSERT_EQ(index->load_report().source, indexer::LoadReport::Source::own);
        spit(repo() / "go/later.go", "package main\n\nfunc later() {}\n");
        spit(repo() / "pkg/store.py",
             slurp(repo() / "pkg/store.py") + "\n\ndef extra():\n    pass\n");
        const auto report = index->settle();
        EXPECT_TRUE(index->complete());
        EXPECT_EQ(index->discards(), 1U);
        EXPECT_NE(index->load_report().discarded, "");
        expect_fresh(*report.snapshot);
        EXPECT_NO_THROW(read_every_file(*report.snapshot));
    }
    auto again = open(); // its checkpoint is a good one
    again->load_answers();
    EXPECT_EQ(again->load_report().source, indexer::LoadReport::Source::own);
    EXPECT_NO_THROW(read_every_file(*again->snapshot()));
    spit(repo() / "go/more.go", "package main\n\nfunc more() {}\n");
    const auto report = again->settle();
    EXPECT_EQ(again->discards(), 0U);
    expect_fresh(*report.snapshot);
}

TEST_F(DamagedCacheTest, AQueryMeetsItAndTheNextRequestStartsOver) {
    damaged_checkpoint(cache());
    auto index = open();
    index->reconcile();
    index->load_answers();
    const auto held = index->snapshot();
    EXPECT_THROW(read_every_file(*held), cache::CacheRejected);
    index->catch_up();
    EXPECT_EQ(index->discards(), 1U);
    const auto emptied = index->snapshot();
    EXPECT_TRUE(emptied->files().empty());
    EXPECT_EQ(emptied->status().pending, held->files().size()) << "it says what is missing";
    EXPECT_GT(emptied->status().epoch, held->status().epoch);
    expect_fresh(*index->settle().snapshot);
    EXPECT_THROW(read_every_file(*held), cache::CacheRejected) << "an old answer stays what it was";
    index->catch_up();
    EXPECT_EQ(index->discards(), 1U) << "and discards nothing a second time";
}

TEST_F(DamagedCacheTest, NoProcessOpensItTwice) {
    damaged_checkpoint(cache());
    {
        auto index = open();
        index->load_answers();
        EXPECT_THROW(read_every_file(*index->snapshot()), cache::CacheRejected);
    } // a one-shot verb that failed: nothing was integrated
    auto next = open();
    EXPECT_EQ(next->load_report().source, indexer::LoadReport::Source::none);
    expect_fresh(*next->settle().snapshot);
}

// `ulsp sync` beside a daemon: both write. What one of them found undecodable is the
// checkpoint it opened, not the good one the other has put in its place since.
TEST_F(DamagedCacheTest, WhatAnotherWriterPublishedSinceStays) {
    damaged_checkpoint(cache());
    auto first = open();
    first->load_answers();
    {
        auto second = open();
        second->load_answers();
        EXPECT_THROW(read_every_file(*second->snapshot()), cache::CacheRejected);
        second->settle();
        EXPECT_EQ(second->discards(), 1U);
    } // checkpoints as it closes
    const auto published = cache::read_meta(cache()).sequence;
    EXPECT_THROW(read_every_file(*first->snapshot()), cache::CacheRejected);
    first->catch_up();
    ASSERT_EQ(first->discards(), 1U);
    ASSERT_TRUE(fs::exists(cache() / cache::index_file)) << "the second writer's is gone";
    EXPECT_EQ(cache::read_meta(cache()).sequence, published);
    auto next = open();
    next->load_answers();
    EXPECT_EQ(next->load_report().source, indexer::LoadReport::Source::own);
    EXPECT_NO_THROW(read_every_file(*next->snapshot()));
    // The first writer carries on from source, over the other's checkpoint.
    expect_fresh(*first->settle().snapshot);
    ASSERT_TRUE(first->checkpoint().has_value());
    EXPECT_GT(cache::read_meta(cache()).sequence, published);
}

TEST_F(DamagedCacheTest, OnlyTheCheckpointThatIsMeantIsDiscarded) {
    auto index = open();
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto older = index->last_written().fingerprint;
    EXPECT_EQ(cache::CheckpointReader(cache()).fingerprint(), older) << "written and read alike";
    spit(repo() / "go/later.go", "package main\n\nfunc later() {}\n");
    index = open(); // no watcher here: its walk finds the file
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto newer = index->last_written().fingerprint;

    cache::discard_checkpoint(cache(), older);
    EXPECT_EQ(cache::CheckpointReader(cache()).fingerprint(), newer);
    cache::discard_checkpoint(cache(), newer);
    EXPECT_FALSE(fs::exists(cache() / cache::index_file));
    EXPECT_NO_THROW(cache::discard_checkpoint(cache(), newer)) << "gone already";
}

TEST_F(DamagedCacheTest, AnOverlayBaseIsDroppedWithIt) {
    const fs::path base = scratch_.path() / "base";
    fs::create_directories(base);
    damaged_checkpoint(base);
    auto o = options();
    o.base_dir = base;
    auto index = open(std::move(o));
    spit(repo() / "go/later.go", "package main\n\nfunc later() {}\n");
    const auto report = index->settle();
    EXPECT_TRUE(index->complete());
    EXPECT_EQ(index->base(), nullptr);
    expect_fresh(*report.snapshot);
}

// How a file was resolved is read when a change comes by it, in the middle of the apply.
TEST_F(DamagedCacheTest, AnApplyThatMeetsADamagedResolutionResolvesAnew) {
    const auto before = open()->settle().snapshot;
    const auto languages = analysis::parse::borrowed(analysis::parse::LanguageRegistry::builtin());
    const auto copy = [](const indexer::RecordPtr& record) {
        return std::make_shared<indexer::FileRecord>(*record);
    };
    std::vector<std::shared_ptr<indexer::FileRecord>> all;
    for (const auto& record : before->files()) {
        all.push_back(copy(record));
    }
    indexer::LiveIndex saved(repo().string(), languages);
    saved.apply(all, {});
    indexer::LiveIndex::Resolutions encoded(saved);
    while (encoded.encode(saved, 100)) {
    }
    const auto section = damaged_part(encoded.finish(), source_ordinal(*saved.model()));
    ASSERT_NE(section, nullptr);
    indexer::LiveIndex live(repo().string(), languages);
    live.adopt(
        saved.model(),
        [section] { return std::make_shared<const cache::StoredResolutions>(*section, section); },
        saved.node_end());
    const auto prepared = live.prepare();
    EXPECT_TRUE(prepared.problems.empty()) << prepared.problems.front().what;
    EXPECT_TRUE(prepared.restored) << "nothing has read the damage yet";

    spit(repo() / "pkg/store.py", slurp(repo() / "pkg/store.py") + "\n\ndef extra():\n    pass\n");
    const auto after = open()->settle().snapshot;
    const auto stats = live.apply({copy(after->files()[*after->file_index("pkg/store.py")])}, {});
    EXPECT_TRUE(stats.materialized);
    ASSERT_EQ(stats.problems.size(), 1U);
    expect_fresh(*live.publish({}, nullptr));
}

// The seam itself: whatever an apply throws, half of it is never built upon.
TEST_F(DamagedCacheTest, AnApplyThatThrowsLeavesTheLiveIndexAsItWas) {
    auto index = open();
    const auto records = index->settle().snapshot;
    indexer::LiveIndex live(
        repo().string(), analysis::parse::borrowed(analysis::parse::LanguageRegistry::builtin()));
    std::vector<std::shared_ptr<indexer::FileRecord>> all;
    for (const auto& record : records->files()) {
        all.push_back(std::make_shared<indexer::FileRecord>(*record));
    }
    live.apply(all, {});
    const auto before = live.publish({}, nullptr);
    const auto node_end = live.node_end();
    // The first removal is done when the second turns out impossible.
    EXPECT_THROW(live.apply({}, {"pkg/store.py", "no/such.py"}), core::InvariantError);
    EXPECT_FALSE(live.live());
    EXPECT_TRUE(live.model()->file_index("pkg/store.py").has_value());
    EXPECT_GE(live.node_end(), node_end);
    EXPECT_EQ(edges(*live.publish({}, nullptr)), edges(*before));
    // Again, when the apply first has to build its graph from the records.
    const auto model = live.model();
    EXPECT_THROW(live.apply({}, {"no/such.py"}), core::InvariantError);
    EXPECT_EQ(live.model(), model) << "every symbol has another id now";

    live.apply({}, {"go/main.go"});
    fs::remove(repo() / "go/main.go");
    expect_fresh(*live.publish({}, nullptr));
}

} // namespace
} // namespace ulsp::test
