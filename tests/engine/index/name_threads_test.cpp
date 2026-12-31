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
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
    void expect_same(std::span<const std::uint32_t> nodes,
                     const std::vector<indexer::NameUses>& want,
                     const std::vector<indexer::NameUses>& got) const {
        ASSERT_EQ(nodes.size(), want.size());
        ASSERT_EQ(nodes.size(), got.size());
        std::size_t found = 0;
        for (std::size_t i = 0; i < want.size(); ++i) {
            const auto& a = want[i];
            const auto& b = got[i];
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

struct ScanLimit {
    std::size_t limit;
    bool second_half = false;
};

class NameThreadsLimit : public NameThreads, public testing::WithParamInterface<ScanLimit> {};

TEST_P(NameThreadsLimit, SeveralSayWhatOneDoes) {
    load_samples();
    const auto all = every_symbol();
    ASSERT_GT(all.size(), 1000U);
    const auto [limit, second_half] = GetParam();
    std::span<const std::uint32_t> nodes = all;
    if (limit == 50) {
        // Compare every symbol over both cases, each scanning the entire workspace.
        const auto middle = nodes.size() / 2;
        nodes = second_half ? nodes.subspan(middle) : nodes.first(middle);
    }
    indexer::NameScan scan{.root = repo(),
                           .limit = limit,
                           .strings_count = limit == 1,
                           .indexed_words = limit != 50,
                           .again = limit == 50};
    const auto one = indexer::unexplained_uses(*snap_, nodes, scan);
    scan.threads = several;
    expect_same(nodes, one, indexer::unexplained_uses(*snap_, nodes, scan));
}

INSTANTIATE_TEST_SUITE_P(Limits, NameThreadsLimit,
                         testing::Values(ScanLimit{1}, ScanLimit{3}, ScanLimit{50},
                                         ScanLimit{50, true}));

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
class NameThreadsResume : public NameThreads, public testing::WithParamInterface<bool> {};

TEST_P(NameThreadsResume, AScanCutShortGoesOnToTheSameAnswer) {
    load_samples();
    const auto all_nodes = every_symbol();
    ASSERT_GT(all_nodes.size(), 1000U);
    const std::span<const std::uint32_t> symbols = all_nodes;
    const auto middle = symbols.size() / 2;
    // Both halves ask about disjoint symbols across the same whole workspace.
    const auto nodes = GetParam() ? symbols.subspan(middle) : symbols.first(middle);
    indexer::NameScan scan{.root = repo(), .limit = 2, .strings_count = true, .threads = several};
    const auto all = indexer::unexplained_uses(*snap_, nodes, scan);
    ASSERT_TRUE(std::ranges::all_of(all, &indexer::NameUses::complete));
    indexer::ScanProgress progress;
    scan.progress = &progress;
    std::vector<indexer::NameUses> uses;
    int calls = 0;
    bool done = false;
    while (!done && ++calls < 200) {
        const auto had = progress.files();
        scan.expired = [&progress, had] { return progress.files() >= had + 120; };
        uses = indexer::unexplained_uses(*snap_, nodes, scan);
        done = std::ranges::all_of(uses, &indexer::NameUses::complete);
        ASSERT_TRUE(done || progress.files() > had) << "after " << calls << " calls";
    }
    EXPECT_GT(calls, 2) << "it has to go on more than once";
    ASSERT_TRUE(done);
    expect_same(nodes, all, uses);
}

INSTANTIATE_TEST_SUITE_P(Halves, NameThreadsResume, testing::Bool(), [](const auto& test_case) {
    return test_case.param ? "Second" : "First";
});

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
