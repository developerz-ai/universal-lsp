// A file is read twice: the workspace hashes it, then the index parses it. A
// writer that truncates and rewrites can be caught between the two, and when it
// puts back the very bytes the workspace hashed, its event alone says "nothing
// changed". The index must still end up with what is on disk.
#include "../workspace/fake_watcher.hpp"
#include "index_fixture.hpp"

#include <map>

namespace ulsp::test {
namespace {

class ReadRaceTest : public IndexFixture {
protected:
    std::unique_ptr<indexer::WorkspaceIndex> watched() {
        auto o = options();
        o.watcher = [this](const fs::path&) { return fake_watcher(kernel_); };
        return open(std::move(o));
    }

    /// Whether the index holds `path` exactly as it is on disk.
    bool as_on_disk(const indexer::WorkspaceIndex& index, const std::string& path) const {
        const auto file = index.snapshot()->file_index(path);
        return file.has_value() &&
               index.snapshot()->files()[*file]->content == core::hash128(slurp(repo() / path));
    }

    FakeKernel kernel_;
};

TEST_F(ReadRaceTest, AFileReadMidRewriteIsReadAgainWhenItsWriterIsDone) {
    // By its name, by its first line, as configuration: each is read its own way.
    const std::map<std::string, std::string> files{
        {"src/fresh.ts", "export function freshFn(): number { return 1; }\n"},
        {"bin/fresh", "#!/usr/bin/env python3\ndef fresh_tool():\n    return 1\n"},
        {"fresh/tsconfig.json", "{ \"compilerOptions\": { \"baseUrl\": \".\" } }\n"},
    };
    for (const auto& [path, text] : files) {
        spit(repo() / path, text);
    }
    auto index = watched();
    index->reconcile(); // hashed whole
    for (const auto& [path, text] : files) {
        spit(repo() / path, ""); // the writer truncates; its events are still to come
    }
    index->settle();
    EXPECT_FALSE(index->complete());
    EXPECT_EQ(index->snapshot()->status().pending, files.size());
    for (const auto& [path, text] : files) {
        spit(repo() / path, text);
    }
    index->settle();
    for (const auto& [path, text] : files) {
        EXPECT_TRUE(as_on_disk(*index, path)) << path;
    }
    EXPECT_EQ(indexer::resolve_symbol(*index->snapshot(), "freshFn").size(), 1U);
    EXPECT_TRUE(index->complete());
}

TEST_F(ReadRaceTest, AFileReplacedWhileItWasReadIsReadAgain) {
    const fs::path file = repo() / "src/fresh.ts";
    const std::string text = "export function freshFn(): number { return 1; }\n";
    spit(file, text);
    auto index = watched();
    index->reconcile();
    fs::remove(file); // unlink, then create: gone when the index reads it
    index->settle();
    EXPECT_FALSE(index->snapshot()->file_index("src/fresh.ts").has_value());
    index->settle(); // absence is now independently confirmed, not a collision
    EXPECT_TRUE(index->complete());
    spit(file, text);
    kernel_.path("src/fresh.ts");
    index->settle();
    EXPECT_TRUE(as_on_disk(*index, "src/fresh.ts"));
}

TEST_F(ReadRaceTest, ADeferredSaveKeepsTheLastRecordUntilTheNewBytesAreReady) {
    const std::string path = "src/fresh.ts";
    const std::string before = "export function priorFn(): number { return 1; }\n";
    const std::string after = "export function finalFn(): number { return 3; }\n";
    spit(repo() / path, before);
    auto index = watched();
    index->settle();
    ASSERT_TRUE(index->complete());

    spit(repo() / path, "export function intermediateFn(): number { return 2; }\n");
    kernel_.path(path);
    index->catch_up(); // accept the intermediate hash without extracting it
    spit(repo() / path, "");
    index->settle();
    const auto partial = index->snapshot();
    ASSERT_EQ(partial->status().pending, 1U);
    const auto row = partial->file_index(path);
    ASSERT_TRUE(row);
    EXPECT_EQ(partial->files()[*row]->content, core::hash128(before));
    EXPECT_EQ(indexer::resolve_symbol(*partial, "priorFn").size(), 1U);

    spit(repo() / path, after);
    index->settle(); // no second notification
    EXPECT_TRUE(index->complete());
    EXPECT_EQ(index->snapshot()->status().pending, 0U);
    EXPECT_TRUE(as_on_disk(*index, path));
    EXPECT_EQ(indexer::resolve_symbol(*index->snapshot(), "finalFn").size(), 1U);
    EXPECT_TRUE(indexer::resolve_symbol(*index->snapshot(), "priorFn").empty());
}

// Its event comes to nobody: the next process compares the cache with the disk.
TEST_F(ReadRaceTest, TheNextProcessReadsItAgainToo) {
    const fs::path file = repo() / "src/fresh.ts";
    const std::string text = "export function freshFn(): number { return 1; }\n";
    spit(file, text);
    // Long past the racy window: the stat alone would prove the file unchanged.
    const auto written = fs::last_write_time(file) - std::chrono::hours(1);
    fs::last_write_time(file, written);
    {
        auto index = watched();
        index->reconcile();
        spit(file, "");
        index->settle();
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    spit(file, text);
    fs::last_write_time(file, written);
    auto index = watched();
    index->settle();
    EXPECT_TRUE(as_on_disk(*index, "src/fresh.ts"));
}

} // namespace
} // namespace ulsp::test
