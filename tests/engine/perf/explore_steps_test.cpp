// What `explore` says of a symbol everything calls grows with its callers and no faster,
// counted in steps (steps.hpp). Each compared with every other, 30,000 of them took seconds.
#include "../index/index_fixture.hpp"
#include "mcp/tools/explore_blast.hpp"
#include "mcp/tools/explore_sites.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

/// The most growth() of work that puts its input in order: 8 * n log 8n over n log n.
constexpr double in_order = 16;

class ExploreSteps : public IndexFixture {
protected:
    /// The steps of both sections about a `hub` that `callers` functions call, `together` of
    /// them in each file.
    std::uint64_t steps_about_a_hub(int callers, int together) {
        fs::remove_all(repo());
        spit(repo() / "core.py", "def hub():\n    return 1\n");
        const std::string head = "from core import hub\n";
        std::string text = head;
        for (int i = 1; i <= callers; ++i) {
            text += "\n\ndef c" + std::to_string(i) + "():\n    return hub()\n";
            if (i % together == 0 || i == callers) {
                spit(repo() / "app" / ("m" + std::to_string(i) + ".py"), text);
                text = head;
            }
        }
        const auto index = open(options(scratch_.path() / ("cache" + std::to_string(callers))));
        const auto snap = index->settle().snapshot;
        const auto rows = indexer::resolve_symbol(*snap, "core.py:hub");
        const mcp::ToolEnv env{snap,    repo(),  mcp::Deadline(clock_, std::chrono::hours{1}),
                               nullptr, nullptr, {}};
        mcp::detail::SourceCache sources(*snap, repo());
        bool cut = false;
        std::string blast;
        std::string uses;
        const auto taken = steps_of([&] {
            blast = mcp::detail::blast_radius(env, rows, cut);
            uses = mcp::detail::call_sites(env, sources, rows, 24000, cut);
        });
        EXPECT_FALSE(cut);
        EXPECT_NE(blast.find(" — " + std::to_string(callers) + " callers in "), std::string::npos)
            << blast;
        EXPECT_NE(uses.find("**Uses of `hub`** (" + std::to_string(callers) + ")"),
                  std::string::npos)
            << uses;
        return taken;
    }
};

TEST_F(ExploreSteps, CallersInManyFilesAreReadOnce) {
    EXPECT_LE(growth([&](int callers) { return steps_about_a_hub(callers, 1); }, 25), in_order);
}

TEST_F(ExploreSteps, CallersInOneFileAreReadOnce) {
    EXPECT_LE(growth([&](int callers) { return steps_about_a_hub(callers, callers); }, 100),
              in_order);
}

// Whatever the name stands in that only the syntax tells is parsed for the first answer. Every
// `explore` of a name parsed those files again: with their trees kept the next one costs what
// looking at the places does, whoever asks for a tree and wherever from.
TEST_F(ExploreSteps, AnAnswerAskedAgainParsesNothingAgain) {
    fs::remove_all(repo());
    spit(repo() / "core.py", "def hub():\n    return 1\n\n\ndef f():\n    return hub()\n");
    std::string filler;
    for (int i = 0; i < 40; ++i) {
        filler += "\n\ndef p" + std::to_string(i) + "(a, b):\n    return a + b\n";
    }
    for (int i = 0; i < 20; ++i) {
        spit(repo() / "app" / ("m" + std::to_string(i) + ".py"),
             "def g" + std::to_string(i) + "(hub):\n    return hub\n" + filler);
    }
    const auto index = open();
    const auto snap = index->settle().snapshot;
    const auto rows = indexer::resolve_symbol(*snap, "core.py:hub");
    const mcp::ToolEnv env{snap,    repo(),  mcp::Deadline(clock_, std::chrono::hours{1}),
                           nullptr, nullptr, {}};
    bool cut = false;
    std::string said;
    const auto ask = [&] {
        return steps_of([&] { said = mcp::detail::blast_radius(env, rows, cut); });
    };
    const auto first = ask();
    const auto before = said;
    const auto again = ask();
    EXPECT_EQ(said, before);
    EXPECT_FALSE(cut);
    RecordProperty("first", std::to_string(first));
    RecordProperty("again", std::to_string(again));
    std::printf("first %llu steps, again %llu\n", static_cast<unsigned long long>(first),
                static_cast<unsigned long long>(again));
    EXPECT_LT(again, first / 5);
    EXPECT_GT(again, 0U);
}

} // namespace
} // namespace ulsp::test
