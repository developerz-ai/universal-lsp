// What a plan asks the disk for, of an index and no server: the symbolic links to what moves.
#include "../index/index_fixture.hpp"
#include "engine/edit/move_plan.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace ulsp::test {
namespace {

#if !defined(_WIN32)
class MovePlanLinks : public IndexFixture {
protected:
    static constexpr std::size_t links = 40;
    static constexpr std::size_t named = 5;

    /// The plan to move src/log.ts, to which `links` symbolic links lead. `time_is_up` hears of
    /// each time that it is asked.
    edit::MovePlan plan(const std::function<bool()>& time_is_up) {
        fs::create_directories(repo() / "links");
        for (std::size_t i = 0; i < links; ++i) {
            fs::create_symlink("../src/log.ts", repo() / "links" / ("log" + std::to_string(i)));
        }
        const auto index = open();
        const auto snap = index->settle().snapshot;
        edit::MoveRequest request;
        request.moves.push_back({"src/log.ts", "src/lib/log.ts"});
        request.mentions = named;
        const edit::MoveSources sources{
            .facts = [&](std::uint32_t file) -> const analysis::extract::FileFacts& {
                return snap->files()[file]->extracted->surface();
            },
            .text = [&](std::uint32_t file) -> std::optional<std::string> {
                return slurp(repo() / snap->files()[file]->path);
            },
            .expired = {},
            .enough_told = time_is_up};
        return edit::plan_move(*snap, repo(), request, sources);
    }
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
    const auto all = asked;
    EXPECT_GE(all, links) << "each is a file to ask the disk for";
    fs::remove_all(repo() / "links");
    asked = 0;
    const auto out = plan([&] { return ++asked == all; }); // at the last
    EXPECT_TRUE(out.links_unread);
    EXPECT_EQ(out.unsearched, 0U) << "every file had its turn";
}
#endif

} // namespace
} // namespace ulsp::test
