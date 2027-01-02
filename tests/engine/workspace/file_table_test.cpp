#include "../core/temp_dir.hpp"
#include "engine/core/hash.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/file_table.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::workspace;
using ulsp::core::FileId;
using ulsp::core::hash128;

constexpr std::int64_t second = 1'000'000'000;

ObservedFile seen(std::string path, std::string_view bytes, std::int64_t mtime_ns,
                  std::uint64_t inode = 1) {
    return {std::move(path), FileStat{bytes.size(), mtime_ns, inode}, Content{hash128(bytes)}, {}};
}

std::vector<ObservedFile> one(ObservedFile f) {
    std::vector<ObservedFile> v;
    v.push_back(std::move(f));
    return v;
}

TEST(EngineFileTable, AddModifyRemove) {
    FileTable table;
    std::vector<ObservedFile> first;
    first.push_back(seen("a.c", "a", 10 * second));
    first.push_back(seen("b.c", "b", 10 * second));
    const TableDelta added = table.apply(std::move(first), {}, 100 * second);
    EXPECT_EQ(added.added.size(), 2U);
    const FileId a = *table.find("a.c");

    const TableDelta modified = table.apply(one(seen("a.c", "a2", 20 * second)), {}, 100 * second);
    EXPECT_EQ(modified.modified, (std::vector<FileId>{a}));

    const std::vector<std::string> gone = {"a.c"};
    const TableDelta removed = table.apply({}, gone, 100 * second);
    EXPECT_EQ(removed.removed, (std::vector<FileId>{a}));
    EXPECT_FALSE(table.find("a.c"));
    EXPECT_FALSE(table.live(a));
    EXPECT_EQ(table.path(a), "a.c") << "a tombstone keeps its path for change reports";

    const TableDelta again = table.apply(one(seen("a.c", "new", 30 * second)), {}, 100 * second);
    ASSERT_EQ(again.added.size(), 1U);
    EXPECT_TRUE(table.live(again.added[0]));
    EXPECT_EQ(table.hash(again.added[0]), hash128("new"));
    EXPECT_EQ(table.live_count(), 2U);
}

// A tool that writes a file and removes it again, all day, left a row for each time.
TEST(EngineFileTable, ARemovedFileMakesRoomForALaterOneAndForNoneOfItsOwnBatch) {
    FileTable table;
    static_cast<void>(table.apply(one(seen("kept.c", "kept", 10 * second)), {}, 100 * second));
    std::string before;
    for (int i = 0; i < 1000; ++i) {
        const std::string name = "tmp" + std::to_string(i);
        std::vector<std::string> gone;
        if (!before.empty()) {
            gone.push_back(before);
        }
        const TableDelta delta =
            table.apply(one(seen(name, name, 10 * second)), gone, 100 * second);
        ASSERT_EQ(delta.added.size(), 1U);
        EXPECT_EQ(table.path(delta.added.front()), name);
        ASSERT_EQ(delta.removed.size(), gone.size());
        if (!gone.empty()) {
            EXPECT_NE(delta.removed.front(), delta.added.front());
            EXPECT_EQ(table.path(delta.removed.front()), before) << "for who reports it";
            EXPECT_FALSE(table.live(delta.removed.front()));
        }
        before = name;
    }
    EXPECT_EQ(table.live_count(), 2U);
    EXPECT_EQ(table.rows(), 3U);
    EXPECT_EQ(table.hash(*table.find("kept.c")), hash128("kept"));
}

TEST(EngineFileTable, RenameIsTheSameHashAmongGoneAndNewInOneBatch) {
    FileTable table;
    std::vector<ObservedFile> first;
    first.push_back(seen("old/name.c", "int x;", 1 * second));
    first.push_back(seen("other.c", "int y;", 1 * second));
    static_cast<void>(table.apply(std::move(first), {}, 100 * second));
    const FileId id = *table.find("old/name.c");

    const std::vector<std::string> gone = {"old/name.c"};
    const TableDelta delta =
        table.apply(one(seen("new/name.c", "int x;", 2 * second, 7)), gone, 100 * second);
    ASSERT_EQ(delta.renamed.size(), 1U);
    EXPECT_EQ(delta.renamed[0].file, id) << "the id moves with the content";
    EXPECT_EQ(delta.renamed[0].from, "old/name.c");
    EXPECT_TRUE(delta.added.empty());
    EXPECT_TRUE(delta.removed.empty());
    EXPECT_EQ(table.find("new/name.c"), id);
    EXPECT_FALSE(table.find("old/name.c"));
    EXPECT_EQ(table.path(id), "new/name.c");
}

TEST(EngineFileTable, DifferentContentIsDeleteAndCreateNotRename) {
    FileTable table;
    static_cast<void>(table.apply(one(seen("a.c", "one", 1 * second)), {}, 100 * second));
    const std::vector<std::string> gone = {"a.c"};
    const TableDelta delta = table.apply(one(seen("b.c", "two", 2 * second)), gone, 100 * second);
    EXPECT_TRUE(delta.renamed.empty());
    EXPECT_EQ(delta.added.size(), 1U);
    EXPECT_EQ(delta.removed.size(), 1U);
}

TEST(EngineFileTable, DuplicateContentRenamesPairDeterministicallyByPath) {
    FileTable table;
    std::vector<ObservedFile> first;
    first.push_back(seen("a1", "same", 1 * second));
    first.push_back(seen("a2", "same", 1 * second));
    static_cast<void>(table.apply(std::move(first), {}, 100 * second));
    const FileId a1 = *table.find("a1");
    const FileId a2 = *table.find("a2");
    std::vector<ObservedFile> moved;
    moved.push_back(seen("b2", "same", 2 * second));
    moved.push_back(seen("b1", "same", 2 * second));
    const std::vector<std::string> gone = {"a2", "a1"};
    const TableDelta delta = table.apply(std::move(moved), gone, 100 * second);
    ASSERT_EQ(delta.renamed.size(), 2U);
    EXPECT_EQ(table.find("b1"), a1);
    EXPECT_EQ(table.find("b2"), a2);
}

TEST(EngineFileTable, TouchWithoutContentChangeIsNotAChange) {
    FileTable table;
    static_cast<void>(table.apply(one(seen("a.c", "same", 1 * second)), {}, 100 * second));
    const TableDelta delta = table.apply(one(seen("a.c", "same", 50 * second)), {}, 200 * second);
    EXPECT_TRUE(delta.empty());
    EXPECT_EQ(delta.touched, 1U);
    EXPECT_EQ(table.stat(*table.find("a.c")).mtime_ns, 50 * second) << "stat refreshed";
}

TEST(EngineFileTable, StatFastPathTrustsOnlyNonRacyEntries) {
    FileTable table;
    static_cast<void>(table.apply(one(seen("old.c", "x", 10 * second)), {}, 100 * second));
    const FileId old_file = *table.find("old.c");
    const FileStat old_stat = table.stat(old_file);
    EXPECT_TRUE(table.unchanged(old_file, old_stat));
    FileStat moved = old_stat;
    moved.mtime_ns += 1;
    EXPECT_FALSE(table.unchanged(old_file, moved));
    moved = old_stat;
    moved.inode += 1;
    EXPECT_FALSE(table.unchanged(old_file, moved)) << "replaced by another inode";
    moved = old_stat;
    moved.size += 1;
    EXPECT_FALSE(table.unchanged(old_file, moved));
}

TEST(EngineFileTable, RacyCleanEntryIsRehashedEvenWithAnIdenticalStat) {
    // git's racy-clean case: written, hashed and rewritten (same size) within
    // one timestamp tick. The stat triple is identical; only the bytes differ.
    FileTable table;
    const std::int64_t tick = 100 * second;
    static_cast<void>(table.apply(one(seen("r.c", "aaaa", tick)), {}, tick));
    const FileId id = *table.find("r.c");
    EXPECT_FALSE(table.unchanged(id, table.stat(id))) << "mtime == verification time: racy";

    const TableDelta delta = table.apply(one(seen("r.c", "bbbb", tick)), {}, tick);
    EXPECT_EQ(delta.modified, (std::vector<FileId>{id})) << "the hash caught what stat could not";

    // Verified comfortably later, the same stat becomes trustworthy.
    static_cast<void>(table.apply(one(seen("r.c", "bbbb", tick)), {}, tick + 3 * second));
    EXPECT_TRUE(table.unchanged(id, table.stat(id)));
}

// A signature stands for `unchanged` where there is no table: it equals that of the same
// stat and of no other, and is 0 wherever a stat proves nothing.
TEST(EngineFileTable, ASignatureSaysWhatUnchangedSays) {
    FileTable table;
    static_cast<void>(table.apply(one(seen("a.c", "one", 10 * second, 4)), {}, 100 * second));
    const FileId a = *table.find("a.c");
    EXPECT_EQ(table.signature(a), signature_of(FileStat{3, 10 * second, 4}));
    for (const FileStat& other :
         {FileStat{4, 10 * second, 4}, FileStat{3, 11 * second, 4}, FileStat{3, 10 * second, 5}}) {
        EXPECT_FALSE(table.unchanged(a, other));
        EXPECT_NE(table.signature(a), signature_of(other));
    }

    static_cast<void>(table.apply(one(seen("racy.c", "two", 99 * second)), {}, 100 * second));
    EXPECT_EQ(table.signature(*table.find("racy.c")), 0U);
    table.read_as(a, hash128("other"));
    EXPECT_EQ(table.signature(a), 0U) << "that stat is of other bytes";
    const std::vector<std::string> gone = {"a.c"};
    static_cast<void>(table.apply({}, gone, 100 * second));
    EXPECT_EQ(table.signature(a), 0U) << "a tombstone";
}

TEST(EngineFileTable, LiveUnderAndLanguage) {
    FileTable table;
    std::vector<ObservedFile> files;
    files.push_back(seen("src/a.h", "1", 1));
    files.push_back(seen("src/b/c.h", "2", 1));
    files.push_back(seen("srcx.h", "3", 1));
    files.back().language = "cpp";
    static_cast<void>(table.apply(std::move(files), {}, 100 * second));
    EXPECT_EQ(table.live_under(std::vector<std::string>{"src/"}).size(), 2U);
    EXPECT_EQ(table.live_under(std::vector<std::string>{""}).size(), 3U);
    const FileId x = *table.find("srcx.h");
    EXPECT_EQ(table.language(x), "cpp");
    EXPECT_EQ(table.language(*table.find("src/a.h")), "");
}

TEST(EngineFileTable, ReadContentsHashesInParallelAndReportsFailures) {
    const ulsp::test::TempDir dir;
    dir.write("a.c", "alpha");
    dir.write("pic.png", std::string("PNG\0", 4));
    std::vector<std::string> paths = {"a.c", "missing.c", "pic.png"};
    for (int i = 0; i < 100; ++i) {
        paths.push_back("f" + std::to_string(i));
        dir.write(paths.back(), std::to_string(i));
    }
    const std::vector<std::uint64_t> sizes(paths.size(), 1);
    ulsp::core::BackgroundPool pool(4);
    const auto reads = read_contents(dir.path(), paths, sizes, pool);
    ASSERT_EQ(reads.size(), paths.size());
    EXPECT_EQ(reads[0].content->hash, hash128("alpha"));
    EXPECT_FALSE(reads[0].content->binary);
    EXPECT_FALSE(reads[1].content);
    EXPECT_FALSE(reads[1].problem.empty());
    EXPECT_TRUE(reads[2].content->binary);
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(reads[3 + static_cast<std::size_t>(i)].content->hash, hash128(std::to_string(i)));
    }
    const std::vector<std::uint64_t> short_sizes(1, 1);
    EXPECT_THROW(static_cast<void>(read_contents(dir.path(), paths, short_sizes, pool)),
                 ulsp::core::InvariantError);
}

} // namespace
