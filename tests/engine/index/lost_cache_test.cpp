// The cache directory changes under an index that is running: `rm -rf ~/.cache`, a cleaner of
// old files, another ulsp that found no index there and made one, a checkpoint that failed half
// way. What the index knows is in memory, or mapped; the next checkpoint is whole again, and
// nothing of what went wrong stays on disk.
#include "../workspace/fake_watcher.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/facts_parts.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/usage.hpp"
#include "index_fixture.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::test {
namespace {

using indexer::LoadReport;

struct Refused : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class LostCacheTest : public IndexFixture {
protected:
    std::set<std::string> stored() const {
        std::set<std::string> out;
        for (const auto& entry : fs::directory_iterator(cache())) {
            out.insert(entry.path().filename().string());
        }
        return out;
    }

    /// The parts the index on disk names.
    std::set<std::string> named() const {
        const auto parts = cache::checkpoint_parts(cache());
        return {parts.begin(), parts.end()};
    }

    void edit(int n) {
        spit(repo() / "go/later.go", "package main\n\nfunc later" + std::to_string(n) + "() {}\n");
        kernel_.path("go/later.go");
        clock_.pass(std::chrono::hours{1});
    }

    /// Of an index that stays open and hears of the edits.
    indexer::IndexOptions watching() {
        auto o = options();
        o.watcher = [this](const fs::path&) { return fake_watcher(kernel_); };
        return o;
    }

    /// The next process starts from the cache, whole, and answers as `index` does.
    void expect_saved(const indexer::WorkspaceIndex& index) {
        const auto wanted = index.snapshot();
        const auto next = open();
        next->load_answers();
        EXPECT_EQ(next->load_report().source, LoadReport::Source::own);
        EXPECT_EQ(next->load_report().discarded, "");
        EXPECT_EQ(symbols(*next->snapshot()), symbols(*wanted));
        EXPECT_EQ(edges(*next->snapshot()), edges(*wanted));
        EXPECT_EQ(next->settle().changed, 0U);
        EXPECT_FALSE(next->snapshot()->search().search("later").empty());
    }

    std::unique_ptr<indexer::WorkspaceIndex> saved() {
        edit(0);
        auto index = open(watching());
        index->settle();
        EXPECT_TRUE(index->checkpoint().has_value());
        return index;
    }

    FakeKernel kernel_;
};

TEST_F(LostCacheTest, ADirectoryThatWasDeletedIsWrittenAnew) {
    auto index = saved();
    fs::remove_all(cache());
    edit(1);
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    EXPECT_TRUE(cache::read_usage(cache()).usage.has_value()) << "whose workspace it is";
    expect_saved(*index);
}

// One that was read from the cache and never went live: its resolutions and its search are
// nowhere but in the files that are gone, which it has mapped.
TEST_F(LostCacheTest, WhatIsOnlyMappedIsWrittenAnewToo) {
    saved().reset();
    auto index = open();
    index->load_answers();
    index->reconcile();
    fs::remove_all(cache());
    index->start_writing();
    ASSERT_TRUE(index->checkpoint().has_value());
    expect_saved(*index);
}

// A cleaner takes files by their age, one here and one there.
TEST_F(LostCacheTest, AnyOneFileMayGo) {
    auto index = saved();
    edit(1);
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    int n = 2;
    for (const auto& name : stored()) {
        SCOPED_TRACE(name);
        fs::remove(cache() / name);
        edit(n++);
        index->settle();
        ASSERT_TRUE(index->checkpoint().has_value());
        expect_saved(*index);
    }
}

// The files' numbers start over in a directory that was made anew, so another ulsp's pack can
// have the name of one of ours.
TEST_F(LostCacheTest, AFileOfTheSameNameIsNotTakenForOurs) {
    auto index = saved();
    int n = 1;
    for (const bool as_long : {false, true}) {
        for (const bool reopened : {false, true}) {
            SCOPED_TRACE(std::string(as_long ? "as long" : "longer") +
                         (reopened ? ", under one that was read from the cache" : ""));
            if (reopened) {
                index.reset();
                index = open(watching());
                index->load_answers();
            }
            for (const auto& name : named()) {
                std::string other = slurp(cache() / name);
                for (std::size_t at = 16; at < other.size(); ++at) { // past the magic
                    other[at] ^= 1;
                }
                other += as_long ? "" : "of another index";
                spit(cache() / "other", other);
                fs::last_write_time(cache() / "other", // its writer had an index to make first
                                    fs::last_write_time(cache() / name) + std::chrono::seconds(1));
                fs::rename(cache() / "other", cache() / name);
            }
            edit(n++);
            index->settle();
            ASSERT_TRUE(index->checkpoint().has_value());
            expect_saved(*index);
        }
    }
}

// A disk that lies, a copy that was cut: whichever file it is and wherever, the next process
// answers what the source says. A byte between two sections is read by nobody, so the index may
// as well be taken as it is; what may not happen is another answer.
TEST_F(LostCacheTest, NoDamagedByteOfAnyFileChangesAnAnswer) {
    std::string wanted;
    {
        const auto index = saved();
        edit(1);
        const auto report = index->settle();
        ASSERT_TRUE(index->checkpoint().has_value()); // two segments and two packs
        wanted = symbols(*report.snapshot) + edges(*report.snapshot);
    }
    const auto whole = scratch_.path() / "whole";
    copy_tree(cache(), whole);
    auto files = named();
    files.insert(std::string(cache::index_file));
    ASSERT_GE(files.size(), 5U);
    std::size_t rebuilt = 0;
    const auto with = [&](const std::string& name, const std::string& bytes) {
        fs::remove_all(cache());
        copy_tree(whole, cache());
        spit(cache() / name, bytes);
        auto o = options();
        o.write_cache = false;
        const auto index = open(std::move(o));
        index->load_answers(); // no file changed: `settle` alone would not read it
        const auto report = index->settle();
        rebuilt += index->load_report().discarded.empty() && index->discards() == 0 ? 0U : 1U;
        EXPECT_EQ(symbols(*report.snapshot) + edges(*report.snapshot), wanted);
    };
    for (const auto& name : files) {
        const std::string bytes = slurp(whole / name);
        for (const std::size_t quarter : {0U, 1U, 2U, 3U}) {
            SCOPED_TRACE(name + ", " + std::to_string(quarter) + " quarters in");
            const std::size_t at = bytes.size() * quarter / 4;
            std::string flipped = bytes;
            flipped.at(at) ^= 0x10;
            with(name, flipped);
            with(name, bytes.substr(0, at));
        }
    }
    EXPECT_GE(rebuilt, files.size() * 7) << "of 8; no cut is taken for whole";
}

// Tried again every half minute while the disk is full, each try would leave another file on it.
TEST_F(LostCacheTest, ACheckpointThatFailsLeavesNoFileBehind) {
    std::string at_step;
    int steps = 0;
    int refuse = 0; // the nth step; 0: none
    auto o = watching();
    o.checkpoint_fault = [&](std::string_view step) {
        if (++steps == refuse) {
            at_step = step;
            throw Refused(at_step);
        }
    };
    edit(0);
    auto index = open(std::move(o));
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto before = stored();
    const auto was_named = named();
    for (refuse = 1; at_step != "cleanup"; ++refuse) {
        ASSERT_LT(refuse, 50);
        steps = 0;
        edit(refuse);
        index->settle();
        EXPECT_THROW(index->checkpoint(), Refused);
        SCOPED_TRACE(at_step + ", step " + std::to_string(refuse));
        if (at_step != "cleanup") {
            EXPECT_EQ(stored(), before);
            EXPECT_EQ(named(), was_named);
        }
    }
    EXPECT_GE(refuse, 12) << "facts, a pack and the index, each with its steps";
    refuse = 0;
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    EXPECT_EQ(cache::unnamed_segments(cache(), index->last_written().segments).size(), 0U);
    expect_saved(*index);
}

} // namespace
} // namespace ulsp::test
