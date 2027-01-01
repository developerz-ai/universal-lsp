// What a plan asks the disk for, of an index and no server: the symbolic links to what moves.
#include "../index/index_fixture.hpp"
#include "engine/edit/move_plan.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace ulsp::test {
namespace {

class MovePlanLinks : public IndexFixture {
protected:
    static constexpr std::size_t links = 40;
    static constexpr std::size_t named = 5;

    void SetUp() override {
        fs::create_directories(repo() / "links");
        for (std::size_t i = 0; i < links; ++i) {
            fs::create_symlink("../src/log.ts", repo() / "links" / ("log" + std::to_string(i)));
        }
        index_ = open();
        snap_ = index_->settle().snapshot;
        ASSERT_TRUE(snap_->file_index("src/log.ts"));
    }

    /// The plan to move src/log.ts, to which `links` symbolic links lead. `time_is_up` hears of
    /// each time that it is asked.
    edit::MovePlan plan(const std::function<bool()>& time_is_up) {
        edit::MoveRequest request;
        request.moves.push_back({"src/log.ts", "src/lib/log.ts"});
        request.mentions = named;
        const edit::MoveSources sources{
            .facts = [&](std::uint32_t file) -> const analysis::extract::FileFacts& {
                return snap_->files()[file]->extracted->surface();
            },
            .text = [&](std::uint32_t file) -> std::optional<std::string> {
                return slurp(repo() / snap_->files()[file]->path);
            },
            .expired = {},
            .enough_told = time_is_up};
        return edit::plan_move(*snap_, repo(), request, sources);
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(MovePlanLinks, AreNamedUpToTheLimitAndCounted) {
    const auto out = plan({});
    std::size_t told = 0;
    for (const auto& each : out.mentions) {
        told += each.line == 0 ? 1U : 0U;
    }
    EXPECT_EQ(told, named);
    EXPECT_EQ(out.more_mentions, links - named);
    EXPECT_FALSE(out.links_unread);
}

TEST_F(MovePlanLinks, AreNotAllReadWhenTheTimeIsUp) {
    std::size_t asked = 0;
    static_cast<void>(plan([&] {
        ++asked;
        return false;
    }));
    EXPECT_GE(asked, links) << "each is a file to ask the disk for";
    asked = 0;
    const auto out = plan([&] { return ++asked == links; }); // the links are read first
    EXPECT_TRUE(out.links_unread);
    EXPECT_EQ(out.unsearched, 0U) << "every file had its turn";
}

// A directory that nobody may read may have one, and those beside it are found all the same.
TEST_F(MovePlanLinks, AreNotAllReadWhereADirectoryIsShut) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root reads any";
    }
    const auto shut = repo() / "a_shut";
    fs::create_directories(shut);
    fs::permissions(shut, fs::perms::none);
    const auto out = plan({});
    fs::permissions(shut, fs::perms::owner_all);
    EXPECT_TRUE(out.links_unread);
    EXPECT_EQ(out.more_mentions, links - named);
}

// What it said there may be elsewhere now.
TEST_F(MovePlanLinks, AFileThatIsGoneIsCountedAsNotSearched) {
    ASSERT_TRUE(fs::remove(repo() / "go/main.go"));
    EXPECT_EQ(plan({}).unsearched, 1U);
}

} // namespace
} // namespace ulsp::test
