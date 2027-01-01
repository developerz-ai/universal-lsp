// A move searches a text for the paths in it: a bundle is one line of a megabyte, and a list of
// paths has thousands of lines. Each place costs what lies between it and the last one, in steps
// (steps.hpp).
#include "../index/index_fixture.hpp"
#include "engine/edit/move_plan.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

std::string repeated(int times, const std::string& text) {
    std::string out;
    for (int i = 0; i < times; ++i) {
        out += text;
    }
    return out;
}

class MoveSteps : public IndexFixture {
protected:
    /// The steps of planning the move `from` to `to` among `files`; `plan_` is the plan.
    std::uint64_t steps_to_move(int n, const std::string& from, const std::string& to,
                                const std::vector<std::pair<std::string, std::string>>& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        const auto index = open(options(scratch_.path() / ("cache" + std::to_string(n))));
        const auto snap = index->settle().snapshot;
        edit::MoveRequest request;
        request.moves.push_back({from, to});
        request.mentions = 20;
        const edit::MoveSources sources{
            .facts = [&](std::uint32_t file) -> const analysis::extract::FileFacts& {
                return snap->files()[file]->extracted->surface();
            },
            .text = [&](std::uint32_t file) -> std::optional<std::string> {
                return slurp(repo() / snap->files()[file]->path);
            },
            .expired = {},
            .enough_told = {}};
        const auto root = repo();
        return steps_of([&] { plan_ = edit::plan_move(*snap, root, request, sources); });
    }

    edit::MovePlan plan_;
};

TEST_F(MoveSteps, TheWordOfAFileInALongLine) {
    const auto cost = [&](int words) {
        const auto taken =
            steps_to_move(words, "src/till.ts", "src/desk.ts",
                          {{"src/till.ts", "export const open = 1;\n"},
                           {"web/list.json", "[\"" + repeated(words, "till ; ") + "\"]\n"}});
        EXPECT_TRUE(plan_.mentions.empty()) << "a word is no path";
        return taken;
    };
    EXPECT_LE(growth(cost, 500), linear);
}

TEST_F(MoveSteps, ThePathsThatALongLinePutsTogether) {
    const auto cost = [&](int paths) {
        const auto taken = steps_to_move(
            paths, "src/till.ts", "src/desk.ts",
            {{"src/till.ts", "export const open = 1;\n"},
             {"web/all.js", repeated(paths, "import(`./src/${n}`);load('./src/' + n);") + "\n"}});
        EXPECT_TRUE(plan_.mentions.empty()) << "they are of web/src";
        return taken;
    };
    EXPECT_LE(growth(cost, 500), linear);
}

TEST_F(MoveSteps, ThePathsOfAFileThatMoves) {
    const auto cost = [&](int paths) {
        const auto taken = steps_to_move(
            paths, "src/list.json", "lib/list.json",
            {{"src/dep.txt", "D"},
             {"src/list.json", "[\n" + repeated(paths, "\"./dep.txt\",\n") + "1]\n"}});
        EXPECT_EQ(plan_.own.size(), static_cast<std::size_t>(paths));
        EXPECT_EQ(plan_.own.back().line, static_cast<std::uint32_t>(paths) + 1);
        return taken;
    };
    EXPECT_LE(growth(cost, 250), linear);
}

} // namespace
} // namespace ulsp::test
