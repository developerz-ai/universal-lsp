// A scan judges its files on several threads (NameScan::threads), and says what it says on one:
// the same places, in the same order, for the same symbols, wherever the limit or the time ends it.
#include "engine/core/error.hpp"
#include "engine/index/affected.hpp"
#include "engine/index/disk_looks.hpp"
#include "engine/index/scan_progress.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ulsp::test {
namespace {

constexpr std::size_t several = 4;

class NameThreads : public NameUses {
protected:
    /// The samples of every plugin, twice over: names that several files have. Written `ago`: of
    /// those just written no stat tells anything.
    void load_samples(std::chrono::hours ago = {}) {
        fs::remove_all(repo());
        for (const auto& entry : fs::recursive_directory_iterator(ULSP_PLUGIN_SAMPLES)) {
            const auto file = entry.path();
            if (entry.is_regular_file() && file.extension() != ".golden" &&
                file.filename() != "CMakeLists.txt") {
                for (const char* copy : {"a", "b"}) {
                    spit(repo() / copy / file.lexically_relative(ULSP_PLUGIN_SAMPLES), slurp(file));
                }
            }
        }
        clock_.pass(ago);
        index_ = open();
        snap_ = index_->settle().snapshot;
        ASSERT_GT(snap_->files().size(), 100U);
    }

    /// The index from its cache, which knows nothing yet of what the syntax says.
    void reopen() {
        snap_.reset();
        index_.reset();
        index_ = open();
        index_->reconcile();
        index_->load_answers();
        snap_ = index_->snapshot();
    }

    std::vector<std::uint32_t> every_symbol() const {
        std::vector<std::uint32_t> out;
        for (analysis::index::Row row = 0; row < snap_->symbols().size(); ++row) {
            if (snap_->symbols().live(row)) {
                out.push_back(snap_->row_node(row));
            }
        }
        return out;
    }

    /// `each` of `got` is what `want` has.
    void expect_same(const std::vector<std::uint32_t>& nodes,
                     const std::vector<indexer::NameUses>& want,
                     const std::vector<indexer::NameUses>& got) const {
        ASSERT_EQ(want.size(), got.size());
        std::size_t found = 0;
        for (std::size_t i = 0; i < want.size(); ++i) {
            const auto& [a, b] = std::pair(want[i], got[i]);
            const bool same = a.unexplained == b.unexplained && a.along == b.along &&
                              a.again == b.again && a.aliases == b.aliases &&
                              a.elsewhere == b.elsewhere && a.taken == b.taken &&
                              a.quoted == b.quoted && a.overridden == b.overridden &&
                              a.unread == b.unread && a.languages == b.languages &&
                              a.more == b.more && a.complete == b.complete && a.left == b.left;
            EXPECT_TRUE(same) << snap_->symbols().qualified_name(snap_->graph().ref(nodes[i]).row);
            found += a.unexplained.size() + a.quoted.size();
        }
        EXPECT_GT(found, 0U);
    }
};

/// By NameScan::limit; a test each, for one with all of them takes longer than a test may.
class NameThreadsLimit : public NameThreads, public testing::WithParamInterface<std::size_t> {};

TEST_P(NameThreadsLimit, SeveralSayWhatOneDoes) {
    load_samples();
    const auto nodes = every_symbol();
    ASSERT_GT(nodes.size(), 1000U);
    const std::size_t limit = GetParam();
    indexer::NameScan scan{.root = repo(),
                           .limit = limit,
                           .strings_count = limit == 1,
                           .indexed_words = limit != 50,
                           .again = limit == 50};
    const auto one = indexer::unexplained_uses(*snap_, nodes, scan);
    scan.threads = several;
    expect_same(nodes, one, indexer::unexplained_uses(*snap_, nodes, scan));
}

INSTANTIATE_TEST_SUITE_P(Limits, NameThreadsLimit, testing::Values(1U, 3U, 50U));

/// A function `run` and `files` files of about `bytes` each that call a parameter of theirs so:
/// that it is one, the syntax alone tells.
Files parameters_called_run(int files, const std::function<std::size_t(int)>& bytes) {
    Files out{{"app/core.py", "def run():\n    return 1\n"}};
    for (int i = 0; i < files; ++i) {
        const auto n = std::to_string(i);
        std::string text = "def g" + n + "(run):\n    return run\n";
        while (text.size() < bytes(i)) {
            text += "\n\ndef p" + std::to_string(text.size()) + "(a, b):\n    return a + b\n";
        }
        out.emplace_back("app/m" + n + ".py", text);
    }
    return out;
}

// `explore` looks with a limit to what is parsed, and parsed one file after the other.
TEST_F(NameThreads, SeveralParseWhatALimitHasRoomFor) {
    load(parameters_called_run(8, [](int) { return 20'000; }));
    std::mutex mutex;
    std::condition_variable met;
    std::set<std::thread::id> on;
    bool alone = false;
    const auto uses = indexer::unexplained_uses(
        *snap_, node("app/core.py:run"),
        {.root = repo(),
         .threads = several,
         .most_parsed = std::size_t{1} << 20,
         .settled = [&](std::uint32_t file, std::uint32_t) {
             if (file < 2) { // core.py, and the first that has to be parsed
                 return false;
             }
             std::unique_lock lock(mutex);
             on.insert(std::this_thread::get_id());
             met.notify_all();
             alone = alone || !met.wait_for(lock, std::chrono::seconds{10},
                                            [&] { return on.size() > 1 || alone; });
             return false;
         }});
    EXPECT_TRUE(uses.complete);
    EXPECT_TRUE(uses.unexplained.empty());
    EXPECT_FALSE(alone) << "one thread read them all";
}

// Which of two files gets what is left of the limit their order decides, however many read them.
TEST_F(NameThreads, ALimitToWhatIsParsedGoesByTheOrderOfTheFiles) {
    load(parameters_called_run(
        40, [](int i) { return static_cast<std::size_t>(1'000 + 7'919 * i % 17'000); }));
    std::set<std::size_t> unread;
    for (const std::size_t most : {std::size_t{0}, std::size_t{9'000}, std::size_t{70'000},
                                   std::size_t{200'000}, std::size_t{1} << 20}) {
        const auto by = [&](std::size_t threads) {
            reopen();
            return indexer::unexplained_uses(
                *snap_, node("app/core.py:run"),
                {.root = repo(), .threads = threads, .most_parsed = most});
        };
        const auto one = by(1);
        const auto of_several = by(several);
        EXPECT_EQ(one.unread, of_several.unread) << most;
        EXPECT_EQ(one.left, of_several.left) << most;
        EXPECT_EQ(one.complete, of_several.complete) << most;
        EXPECT_EQ(one.unexplained, of_several.unexplained) << most;
        unread.insert(one.unread);
    }
    EXPECT_GE(unread.size(), 4U) << "the limits differ in what they leave";
}

// One answer looks several times. The first search here ends after the first of its files that has
// to be parsed, while others read the next ones, and what they learn of those must not reach the
// second: it would leave out less of what its limit has no room for, or as much, by which thread
// was faster.
TEST_F(NameThreads, WhatIsReadBeyondTheEndOfASearchTeachesNobody) {
    auto files = parameters_called_run(6, [](int) { return 20'000; });
    files.emplace_back("app/m0_end.py", "import app.core as c\n\nsetattr(c, \"run\", 1)\n");
    load(files);
    const auto left_out = [&](std::size_t threads) {
        reopen();
        const auto run = node("app/core.py:run");
        const auto first = indexer::unexplained_uses(*snap_, run,
                                                     {.root = repo(),
                                                      .limit = 1,
                                                      .strings_count = true,
                                                      .threads = threads,
                                                      .most_parsed = std::size_t{1} << 20});
        EXPECT_TRUE(first.more);
        EXPECT_EQ(first.quoted.size(), 1U);
        const auto second = indexer::unexplained_uses(
            *snap_, run, {.root = repo(), .threads = threads, .most_parsed = 50'000});
        EXPECT_TRUE(second.left);
        return second.unread;
    };
    EXPECT_EQ(left_out(1), 3U) << "of six files of 20 KB one is known and there is room for two";
    for (int again = 0; again < 50; ++again) {
        ASSERT_EQ(left_out(several), 3U) << again;
    }
}

// Which files are on disk what was indexed is asked by the thread that has to answer: DiskLooks is
// not for several at once, and those that judge the files are given the ones to open.
TEST_F(NameThreads, NoneOfThemAsksTheDiskOfAFile) {
    load_samples(std::chrono::hours{1});
    const auto all = every_symbol();
    std::vector<std::uint32_t> nodes; // few names: of many, every file has one
    for (std::size_t i = 0; i < all.size(); i += all.size() / 40) {
        nodes.push_back(all[i]);
    }
    indexer::NameScan scan{.root = repo(), .limit = 3, .indexed_words = true};
    const auto one = indexer::unexplained_uses(*snap_, nodes, scan);
    indexer::DiskLooks looks;
    scan.looks = &looks;
    scan.threads = several;
    for (int again = 0; again < 2; ++again) {
        const auto of_several = indexer::unexplained_uses(*snap_, nodes, scan);
        ASSERT_EQ(of_several.size(), one.size());
        for (std::size_t i = 0; i < one.size(); ++i) {
            EXPECT_EQ(of_several[i].unexplained, one[i].unexplained);
            EXPECT_EQ(of_several[i].complete, one[i].complete);
        }
    }
    EXPECT_GT(looks.taken(), 0U);
}

// The walk asks a scan at each step, which asks it back whether a place leads anywhere new.
TEST_F(NameThreads, AndSoDoesTheWalkToTheTests) {
    load_samples();
    std::size_t found = 0;
    for (std::uint32_t file = 0; file < snap_->files().size(); file += 40) {
        std::vector<std::uint32_t> seeds{snap_->file_node(file)};
        for (const auto node : every_symbol()) {
            if (snap_->graph().ref(node).file == file) {
                seeds.push_back(node);
            }
        }
        const auto one = indexer::affected_tests(*snap_, seeds, repo());
        const auto of_several =
            indexer::affected_tests(*snap_, seeds, repo(), {.threads = several});
        const auto& path = snap_->files()[file]->path;
        EXPECT_EQ(one.files, of_several.files) << path;
        EXPECT_EQ(one.sure, of_several.sure) << path;
        EXPECT_EQ(one.unlisted, of_several.unlisted) << path;
        EXPECT_EQ(one.all, of_several.all) << path;
        found += one.files.size();
    }
    EXPECT_GT(found, 0U);
}

// Cut short and asked again, until all of it is read, each time on several threads.
TEST_F(NameThreads, AScanCutShortGoesOnToTheSameAnswer) {
    load_samples();
    const auto nodes = every_symbol();
    indexer::NameScan scan{.root = repo(), .limit = 2, .strings_count = true, .threads = several};
    const auto all = indexer::unexplained_uses(*snap_, nodes, scan);
    indexer::ScanProgress progress;
    scan.progress = &progress;
    std::vector<indexer::NameUses> uses;
    int calls = 0;
    bool done = false;
    while (!done && ++calls < 200) {
        const auto had = progress.files();
        scan.expired = [&, had] { return progress.files() >= had + 120; };
        uses = indexer::unexplained_uses(*snap_, nodes, scan);
        done = std::ranges::all_of(uses, &indexer::NameUses::complete);
        ASSERT_TRUE(done || progress.files() > had) << "after " << calls << " calls";
    }
    EXPECT_GT(calls, 2) << "it has to go on more than once";
    expect_same(nodes, all, uses);
}

// A client that gives up has the work stop: each thread is done with the file it is at.
TEST_F(NameThreads, NothingIsOpenedOnceTheTimeIsUp) {
    load_samples();
    std::atomic<std::size_t> opened{0};
    std::atomic<std::size_t> opened_late{0};
    std::atomic<bool> over{false};
    const auto uses =
        indexer::unexplained_uses(*snap_, every_symbol(),
                                  {.root = repo(),
                                   .threads = several,
                                   .expired = [&] { return over.load(); },
                                   .buffer = [&](std::string_view) -> std::optional<std::string> {
                                       opened_late += over ? 1U : 0U;
                                       over = over || ++opened >= 40;
                                       return std::nullopt;
                                   }});
    EXPECT_FALSE(std::ranges::all_of(uses, &indexer::NameUses::complete));
    EXPECT_LE(opened_late, several);
}

// What one of them throws is the scan's, as it is on one thread.
TEST_F(NameThreads, AnErrorOfOneOfThemIsTheScans) {
    load_samples();
    std::atomic<std::size_t> opened{0};
    const indexer::NameScan scan{.root = repo(),
                                 .threads = several,
                                 .buffer = [&](std::string_view) -> std::optional<std::string> {
                                     if (++opened == 60) {
                                         throw core::IoError("test", "no", "none");
                                     }
                                     return std::nullopt;
                                 }};
    EXPECT_THROW((void)indexer::unexplained_uses(*snap_, every_symbol(), scan), core::IoError);
}

} // namespace
} // namespace ulsp::test
