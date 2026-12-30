// An index killed before its first checkpoint (docs/engine/cache.md, "Before the first
// checkpoint"): what was extracted is on disk, the next index goes on from it, and whatever
// the kill left is used whole or not at all. The answers are always those of an index that
// nobody disturbed.
#include "../workspace/fake_watcher.hpp"
#include "damaged_cache.hpp"
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/facts_parts.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/hash.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <fstream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include "engine/core/handles.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ulsp::test {
namespace {

using cache::FactsParts;

struct SimulatedCrash : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// A workspace of one part and a rest.
class FactsPartsTest : public IndexFixture {
protected:
    static constexpr std::size_t generated = FactsParts::part_files + 100;

    FactsPartsTest() {
        for (std::size_t i = 0; i < generated; ++i) {
            const std::string n = std::to_string(i);
            spit(file(i), "from many.m" + std::to_string((i + 1) % generated) + " import f" +
                              std::to_string((i + 1) % generated) + "\n\n\ndef f" + n +
                              "():\n    return f" + std::to_string((i + 1) % generated) + "()\n");
        }
        clock_.pass(std::chrono::hours{1});
    }

    fs::path file(std::size_t i) const {
        return repo() / "many" / ("m" + std::to_string(i) + ".py");
    }

    struct Answers {
        std::string symbols;
        std::string edges;
        std::uint64_t parsed = 0;
    };

    /// Of an index of the workspace as it is now, in a cache of its own.
    Answers undisturbed() {
        const fs::path dir = scratch_.path() / "undisturbed";
        fs::remove_all(dir);
        fs::create_directories(dir);
        const auto index = open(options(dir));
        const auto report = index->settle();
        return {symbols(*report.snapshot), edges(*report.snapshot), report.parsed};
    }

    /// Indexes until the `nth` time `step` is reached, and dies there.
    void die_at(std::string_view step, int nth) {
        auto o = options();
        std::mutex mutex;
        int seen = 0;
        o.checkpoint_fault = [&, step, nth](std::string_view at) {
            const std::scoped_lock lock(mutex);
            if (at == step && ++seen >= nth) { // a dead process takes no further step either
                throw SimulatedCrash(std::string(step));
            }
        };
        auto index = open(std::move(o));
        EXPECT_THROW(index->settle(), SimulatedCrash);
    }

    /// Everything extracted, and dead before the checkpoint.
    void die_before_the_checkpoint() {
        auto o = options();
        o.checkpoint_fault = [](std::string_view at) {
            if (at == "facts") {
                throw SimulatedCrash("facts");
            }
        };
        auto index = open(std::move(o));
        index->settle();
        EXPECT_THROW(index->checkpoint(), SimulatedCrash);
    }

    std::vector<fs::path> segments() const {
        std::vector<fs::path> out;
        for (const auto& entry : fs::directory_iterator(cache())) {
            if (entry.path().extension() == ".ulf") {
                out.push_back(entry.path());
            }
        }
        std::ranges::sort(out);
        return out;
    }

    /// The next index: its answers are `wanted`'s, and its checkpoint opens and says so too.
    indexer::SettleReport go_on(const Answers& wanted) {
        indexer::SettleReport report;
        {
            auto index = open();
            report = index->settle();
            EXPECT_TRUE(index->complete());
            EXPECT_EQ(index->discards(), 0U);
            EXPECT_EQ(symbols(*report.snapshot), wanted.symbols);
            EXPECT_EQ(edges(*report.snapshot), wanted.edges);
            EXPECT_EQ(report.parsed + report.reused, wanted.parsed);
            EXPECT_TRUE(index->checkpoint().has_value());
        }
        auto again = open();
        again->load_answers();
        EXPECT_EQ(again->load_report().source, indexer::LoadReport::Source::own);
        EXPECT_EQ(symbols(*again->snapshot()), wanted.symbols);
        EXPECT_EQ(edges(*again->snapshot()), wanted.edges);
        EXPECT_EQ(again->settle().changed, 0U);
        return report;
    }
};

struct PartCrash {
    std::string_view step;
    int nth;
    std::string name;
};

// Each crash has its own workspace and CPU budget.
class FactsPartCrashTest : public FactsPartsTest, public testing::WithParamInterface<PartCrash> {};

TEST_P(FactsPartCrashTest, APartInterruptedAtAnyStepIsGoneOnFrom) {
    const auto& [step, nth, name] = GetParam();
    const Answers wanted = undisturbed();
    die_at(step, nth);
    EXPECT_FALSE(fs::exists(cache() / cache::index_file));
    ASSERT_EQ(segments().size(), static_cast<std::size_t>(nth - 1));
    spit(cache() / "facts-9.ulf.tmp", "half of a pa"); // a killed process cleans nothing up
    const auto report = go_on(wanted);
    if (nth == 1) {
        EXPECT_EQ(report.reused, 0U);
    } else {
        EXPECT_GE(report.reused, FactsParts::part_files);
    }
    EXPECT_FALSE(fs::exists(cache() / "facts-9.ulf.tmp"));
}

INSTANTIATE_TEST_SUITE_P(
    CrashPoints, FactsPartCrashTest,
    testing::Values(PartCrash{"rename", 1, "FirstRename"}, PartCrash{"part", 2, "SecondPart"},
                    PartCrash{"write", 2, "SecondWrite"}, PartCrash{"write-half", 2, "SecondHalf"},
                    PartCrash{"fsync", 2, "SecondSync"}, PartCrash{"rename", 2, "SecondRename"}),
    [](const auto& test) { return test.param.name; });

TEST_F(FactsPartsTest, WhatWasExtractedIsExtractedNoMoreAndWrittenOnce) {
    const Answers wanted = undisturbed();
    die_before_the_checkpoint();
    EXPECT_FALSE(fs::exists(cache() / cache::index_file));
    const auto left = segments();
    ASSERT_EQ(left.size(), 2U);
    auto index = open();
    const auto report = index->settle();
    EXPECT_EQ(report.parsed, 0U);
    EXPECT_EQ(report.reused, wanted.parsed);
    EXPECT_EQ(symbols(*report.snapshot), wanted.symbols);
    ASSERT_TRUE(index->checkpoint().has_value());
    EXPECT_EQ(index->last_written().facts_bytes, 0U) << "the parts are the checkpoint's own now";
    EXPECT_EQ(segments(), left);
    EXPECT_EQ(cache::unnamed_segments(cache(), index->last_written().segments),
              std::vector<std::string>{});
}

// The other half of "written once": an index nobody kills pays for its parts nothing but
// the files. Its checkpoint names them and encodes no fact again.
TEST_F(FactsPartsTest, AnIndexThatIsNotKilledEncodesItsFactsOnce) {
    auto index = open();
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    EXPECT_EQ(index->last_written().facts_bytes, 0U);
    std::size_t keys = 0;
    std::set<std::string> names;
    for (const auto& segment : index->last_written().segments) {
        keys += segment.keys.size();
        names.insert(segment.file);
        EXPECT_EQ(fs::file_size(cache() / segment.file), segment.bytes);
    }
    EXPECT_EQ(names.size(), 2U);
    std::set<std::string> contents;
    for (const auto& record : index->snapshot()->files()) {
        if (!record->is_config()) {
            contents.insert(std::string(record->language()) + "\n" + slurp(repo() / record->path));
        }
    }
    EXPECT_EQ(keys, contents.size()) << "files of the same bytes have the same facts";
}

// The facts of every file at once are what a large first index was mostly made of. On disk, they
// are read from there as after a warm start: a file at a time, and none is kept.
TEST_F(FactsPartsTest, AnIndexOfManyFilesHoldsNoFactsThatAreOnDisk) {
    const Answers wanted = undisturbed();
    auto index = open();
    const auto report = index->settle();
    EXPECT_EQ(report.parsed, wanted.parsed);
    std::size_t files = 0;
    std::size_t decoded = 0;
    std::set<std::string> contents;
    for (const auto& record : report.snapshot->files()) {
        if (!record->is_config()) {
            ++files;
            decoded += record->extracted->decoded() ? 1U : 0U;
            contents.insert(std::string(record->language()) + "\n" + slurp(repo() / record->path));
        }
    }
    EXPECT_LE(decoded, files - contents.size()) << "one of two files of the same bytes is stored";
    EXPECT_EQ(symbols(*report.snapshot), wanted.symbols);
    EXPECT_EQ(edges(*report.snapshot), wanted.edges);
}

// An index is killed again and again: each one comes further.
TEST_F(FactsPartsTest, EveryKilledIndexLeavesTheNextOneLess) {
    const Answers wanted = undisturbed();
    die_at("part", 2); // one part, the rest lost
    ASSERT_EQ(segments().size(), 1U);
    die_before_the_checkpoint(); // takes that one up, and leaves the rest as another
    ASSERT_EQ(segments().size(), 2U);
    EXPECT_EQ(go_on(wanted).parsed, 0U);
}

TEST_F(FactsPartsTest, AFileChangedSinceIsExtractedAsItIsNow) {
    die_before_the_checkpoint();
    spit(file(0), "def renamed_since():\n    return 1\n");
    fs::remove(file(1));
    spit(repo() / "many/fresh.py", "def fresh():\n    return 2\n");
    clock_.pass(std::chrono::hours{1});
    const Answers wanted = undisturbed();
    const auto report = go_on(wanted);
    EXPECT_EQ(report.parsed, 2U);
}

TEST_F(FactsPartsTest, APartThatIsNotWholeIsNotUsed) {
    const Answers wanted = undisturbed();
    die_before_the_checkpoint();
    const auto parts = segments();
    ASSERT_EQ(parts.size(), 2U);
    { // a page the disk lost
        const auto& part = parts[0];
        auto bytes = slurp(part);
        ASSERT_GT(bytes.size(), 1U);
#if defined(_WIN32)
        const auto intact = bytes;
#endif
        bytes.at(bytes.size() / 2) ^= 0x5a;
#if defined(_WIN32)
        // Deny in-place writes and replacement until the atomic writer reports contention.
        auto reader =
            core::own_handle(::CreateFileW(part.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        ASSERT_NE(reader, nullptr);
        { // The old fixture did not check whether the truncating stream opened.
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            ASSERT_FALSE(out.is_open());
        }
        ASSERT_TRUE(slurp(part) == intact);
        ASSERT_NO_THROW(cache::read_part(cache(), part.filename().string()));

        bool blocked = false;
        cache::write_atomic(part, bytes, [&](std::string_view step) {
            if (step == "rename blocked") {
                blocked = true;
                reader.reset();
            }
        });
        ASSERT_TRUE(blocked);
#else
        cache::write_atomic(part, bytes);
#endif
        ASSERT_TRUE(slurp(part) == bytes);
    }
    { // cut short
        const auto bytes = slurp(parts[1]);
        ASSERT_GT(bytes.size(), 1U);
        const auto truncated = std::string_view(bytes).substr(0, bytes.size() / 2);
        cache::write_atomic(parts[1], truncated);
        ASSERT_TRUE(slurp(parts[1]) == truncated);
    }
    const auto stray = cache() / "facts-77.ulf";
    constexpr std::string_view garbage = "no segment at all";
    cache::write_atomic(stray, garbage);
    ASSERT_TRUE(slurp(stray) == garbage);
    for (const auto& part : {parts[0], parts[1], stray}) {
        SCOPED_TRACE(part.string());
        ASSERT_TRUE(fs::exists(part));
        ASSERT_THROW(cache::read_part(cache(), part.filename().string()), cache::CacheRejected);
    }
    const auto report = go_on(wanted);
    EXPECT_EQ(report.reused, 0U);
    EXPECT_FALSE(fs::exists(stray));
}

// Its checksums are right and its entries do not decode: seen before any of them is used,
// not in the middle of a commit.
TEST_F(FactsPartsTest, APartThatDoesNotDecodeIsNotUsed) {
    const Answers wanted = undisturbed();
    die_before_the_checkpoint();
    ASSERT_GT(damage_facts(cache()), 0U);
    EXPECT_EQ(go_on(wanted).reused, 0U);
}

TEST_F(FactsPartsTest, ARebuildTakesNothingFromThem) {
    const Answers wanted = undisturbed();
    die_before_the_checkpoint();
    auto o = options();
    o.load_cache = false;
    auto index = open(std::move(o));
    const auto report = index->settle();
    EXPECT_EQ(report.reused, 0U);
    EXPECT_EQ(symbols(*report.snapshot), wanted.symbols);
}

// A cache that has an index: a branch switch changes most files, and is killed.
TEST_F(FactsPartsTest, AnIndexedWorkspaceGoesOnToo) {
    open()->settle(); // checkpoints as it closes
    for (std::size_t i = 0; i < generated; ++i) {
        spit(file(i), slurp(file(i)) + "\n\ndef g" + std::to_string(i) + "():\n    pass\n");
    }
    clock_.pass(std::chrono::hours{1});
    const Answers wanted = undisturbed();
    const auto indexed = slurp(cache() / cache::index_file);
    die_at("part", 2);
    EXPECT_EQ(slurp(cache() / cache::index_file), indexed) << "the old index is as it was";
    auto index = open();
    const auto report = index->settle();
    EXPECT_GE(report.reused, FactsParts::part_files);
    EXPECT_LE(report.parsed, generated - FactsParts::part_files);
    EXPECT_EQ(symbols(*report.snapshot), wanted.symbols);
    EXPECT_EQ(edges(*report.snapshot), wanted.edges);
}

// A full disk costs the parts, not the index: its checkpoint tells what is wrong.
TEST_F(FactsPartsTest, ADiskThatRefusesAPartDoesNotStopTheIndex) {
    const Answers wanted = undisturbed();
    auto o = options();
    std::mutex mutex;
    int refused = 0;
    o.checkpoint_fault = [&](std::string_view at) {
        const std::scoped_lock lock(mutex);
        if (at == "write-half" && refused == 0) {
            ++refused;
            throw core::IoError("test", "no space left on device", "none");
        }
    };
    auto index = open(std::move(o));
    const auto report = index->settle();
    EXPECT_EQ(refused, 1);
    EXPECT_TRUE(segments().empty()) << "the first one refused is the last one tried";
    EXPECT_EQ(symbols(*report.snapshot), wanted.symbols);
    ASSERT_TRUE(index->checkpoint().has_value());
    EXPECT_GT(index->last_written().facts_bytes, 0U);
    EXPECT_EQ(segments().size(), 1U);
}

// `ulsp init` beside a daemon that checkpoints: its cleanup removes what no index names, and
// may give the name to a segment of its own.
TEST_F(FactsPartsTest, APartAnotherWriterRemovedIsWrittenAgain) {
    const Answers wanted = undisturbed();
    {
        auto index = open();
        index->settle();
        const auto parts = segments();
        ASSERT_EQ(parts.size(), 2U);
        fs::remove(parts[0]);
        // As a writer does it: another file by the name. This one's bytes are in use here.
        spit(cache() / "other", "another segment by that name");
        fs::rename(cache() / "other", parts[1]);
        ASSERT_TRUE(index->checkpoint().has_value());
        EXPECT_GT(index->last_written().facts_bytes, 0U);
    }
    auto again = open();
    again->load_answers();
    EXPECT_EQ(again->load_report().source, indexer::LoadReport::Source::own);
    EXPECT_EQ(symbols(*again->snapshot()), wanted.symbols);
    EXPECT_EQ(edges(*again->snapshot()), wanted.edges);
}

// What fills a part is the work in it: files, or source that was parsed. A file too large to
// parse is no work, however large.
TEST_F(FactsPartsTest, APartIsFilledByFilesOrByWhatWasParsed) {
    const auto stored = [&](bool unparsed) {
        FactsParts parts(cache(), {}, {}, nullptr);
        for (std::uint64_t i = 1; i <= 6; ++i) {
            analysis::extract::FileFacts facts;
            facts.language = "json";
            facts.unparsed = unparsed;
            auto record = std::make_shared<indexer::FileRecord>();
            record->extracted = std::make_shared<indexer::Extracted>(
                analysis::extract::FactsKey{core::hash128(std::to_string(i)), 1}, std::move(facts),
                std::vector<indexer::DefDigest>{});
            parts.add(std::move(record), FactsParts::part_bytes / 2);
        }
        std::vector<std::size_t> sizes;
        for (const auto& segment : parts.finish()) {
            sizes.push_back(segment.keys.size());
        }
        return sizes;
    };
    EXPECT_EQ(stored(false), (std::vector<std::size_t>{2, 2, 2}));
    EXPECT_EQ(stored(true), (std::vector<std::size_t>{6}));
}

// A save, or a chunk of a few files, is not worth a part.
TEST_F(FactsPartsTest, AFewFilesMakeNoPart) {
    open()->settle();
    auto o = options();
    std::mutex mutex;
    int parts = 0;
    o.checkpoint_fault = [&](std::string_view at) {
        const std::scoped_lock lock(mutex);
        parts += at == "part" ? 1 : 0;
    };
    for (std::size_t i = 0; i < 20; ++i) {
        spit(file(i), slurp(file(i)) + "\n\ndef g():\n    pass\n");
    }
    auto index = open(std::move(o));
    EXPECT_EQ(index->settle().changed, 20U);
    EXPECT_EQ(parts, 0);
}

// Hours of saves: a segment for each would be a file to open for each at every question.
TEST_F(FactsPartsTest, ManySavesDoNotLeaveAFileEach) {
    FakeKernel kernel;
    auto o = options();
    o.watcher = [&](const fs::path&) { return fake_watcher(kernel); };
    auto index = open(std::move(o));
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    constexpr std::size_t saves = 100;
    std::uint64_t rewritten = 0;
    for (std::size_t i = 0; i < saves; ++i) {
        spit(file(i), slurp(file(i)) + "\n\ndef again" + std::to_string(i) + "():\n    pass\n");
        kernel.path("many/m" + std::to_string(i) + ".py");
        ASSERT_EQ(index->settle().changed, 1U);
        ASSERT_TRUE(index->checkpoint().has_value());
        rewritten += index->last_written().facts_bytes > (std::uint64_t{16} << 10U) ? 1U : 0U;
    }
    EXPECT_LE(segments().size(), 70U);
    EXPECT_EQ(rewritten, 1U) << "once for all of them, not with every save";
    const auto now = index->snapshot();
    index.reset();
    index = open();
    index->load_answers();
    EXPECT_EQ(index->load_report().source, indexer::LoadReport::Source::own);
    EXPECT_EQ(symbols(*index->snapshot()), symbols(*now));
    EXPECT_EQ(edges(*index->snapshot()), edges(*now));
}

} // namespace
} // namespace ulsp::test
