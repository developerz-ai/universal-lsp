// What `explore` says of a symbol everything calls grows with its callers and no faster,
// counted in steps (steps.hpp). Each compared with every other, 30,000 of them took seconds.
#include "../index/index_fixture.hpp"
#include "engine/index/read_places.hpp"
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/explore_blast.hpp"
#include "mcp/tools/explore_sites.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

/// The most growth() of work that puts its input in order: 8 * n log 8n over n log n.
constexpr double in_order = 16;

class ExploreSteps : public IndexFixture {
protected:
    /// An answer on this thread alone, whose steps are the ones that are counted.
    mcp::ToolEnv env_of(indexer::SnapshotPtr snap) const {
        mcp::ToolEnv env{std::move(snap), repo(),  mcp::Deadline(clock_, std::chrono::hours{1}),
                         nullptr,         nullptr, {}};
        env.threads = 1;
        return env;
    }

    /// The whole of what `explore` says of `hub`.
    static std::string answer(const mcp::ToolEnv& env) {
        mcp::ExploreParams ask;
        ask.query = "hub";
        return mcp::explore(env, ask).body;
    }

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
        const auto env = env_of(snap);
        mcp::detail::SourceCache sources(*snap, repo());
        std::atomic<bool> cut{false};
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
    const auto env = env_of(snap);
    std::atomic<bool> cut{false};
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

// The searches for who else has a name come to the files of who uses it, and the uses are listed
// from the facts of those: decoded for the searches and thrown away, they were decoded again for
// the list, 184 of the 239 files of a django method.
TEST_F(ExploreSteps, TheFilesOfItsUsersAreDecodedOnce) {
    constexpr int callers = 40;
    fs::remove_all(repo());
    spit(repo() / "core.py", "def hub():\n    return 1\n");
    std::string filler;
    for (int i = 0; i < 30; ++i) {
        filler += "\n\ndef p" + std::to_string(i) + "(a, b):\n    return a + b\n";
    }
    for (int i = 0; i < callers; ++i) {
        spit(repo() / "app" / ("m" + std::to_string(i) + ".py"),
             "from core import hub\n\n\ndef c" + std::to_string(i) + "():\n    return hub()\n" +
                 filler);
    }
    const auto at = options(scratch_.path() / "decoded");
    {
        const auto index = open(at);
        index->settle();
        index->checkpoint();
    }
    // What the two sections take after `ready`, on the index as a checkpoint has it.
    const auto taken = [&](const auto& ready) {
        const auto index = open(at);
        index->reconcile();
        index->load_answers();
        const auto snap = index->snapshot();
        const auto rows = indexer::resolve_symbol(*snap, "core.py:hub");
        const auto env = env_of(snap);
        std::atomic<bool> cut{false};
        mcp::detail::SourceCache sources(*snap, repo());
        return steps_of([&] {
            ready(env, rows);
            (void)mcp::detail::blast_radius(env, rows, cut);
            (void)mcp::detail::call_sites(env, sources, rows, 24000, cut);
        });
    };
    std::uint64_t once = 0; // each file decoded, before anything is asked
    const auto decode = [&](const mcp::ToolEnv& env, const auto&) {
        once = steps_of([&] {
            for (const auto& record : env.snap->files()) {
                (void)record->extracted->facts();
            }
        });
    };
    const auto nothing = [](const auto&, const auto&) {};
    (void)taken(nothing); // what a process does the first time
    const auto known = taken(decode) - once;
    const auto ahead = taken(mcp::detail::read_users) - known;
    const auto twice = taken(nothing) - known;
    const auto decodes = [&](std::uint64_t steps) {
        return static_cast<double>(steps) / static_cast<double>(once);
    };
    std::printf("%.2f decodes of each file, %.2f without reading ahead\n", decodes(ahead),
                decodes(twice));
    // 1.29 and 2.50 measured: the rest of the answer is in both.
    EXPECT_LT(decodes(ahead), 1.6);
    EXPECT_GT(decodes(twice), decodes(ahead) + 0.8) << "it saves nothing";
}

// Who depends on it, which tests run it and where it is used are three searches for one name, and
// each asked the disk whether every file is still the one that was indexed.
TEST_F(ExploreSteps, EachFileIsLookedAtOnceForAWholeAnswer) {
    constexpr int others = 40;
    fs::remove_all(repo());
    spit(repo() / "core.py", "def hub():\n    return 1\n");
    spit(repo() / "app/use.py", "from core import hub\n\n\ndef use():\n    return hub()\n");
    spit(repo() / "tests/test_core.py",
         "from core import hub\n\n\ndef test_hub():\n    assert hub() == 1\n");
    for (int i = 0; i < others; ++i) {
        const auto n = std::to_string(i);
        spit(repo() / "many" / ("m" + n + ".py"), "def f" + n + "():\n    return 1\n");
    }
    clock_.pass(std::chrono::hours{1}); // else no stat proves what they hold
    const auto index = open();
    const auto snap = index->settle().snapshot;
    const auto env = env_of(snap);
    const auto said = answer(env);
    EXPECT_NE(said.find("**Uses of `hub`**"), std::string::npos) << said;
    // Every file but the few that may have the name, and none of them twice.
    EXPECT_GE(env.looks.taken(), static_cast<std::size_t>(others - 5));
    EXPECT_LE(env.looks.taken(), snap->files().size());
}

// A name that is a common word stands in megabytes of files where the syntax has to tell what it
// means, and an answer about it parses them until its budgets are spent. Raised from 64 KiB to
// 1 MiB, those doubled the time of a first `explore` without any test to say so.
TEST_F(ExploreSteps, WhatAnAnswerParsesHasABound) {
    constexpr std::size_t file_bytes = std::size_t{16} << 10;
    constexpr int files = 240; // 3.75 MiB
    fs::remove_all(repo());
    spit(repo() / "core.py", "def hub():\n    return 1\n\n\ndef f():\n    return hub()\n");
    std::string filler = "\n";
    while (filler.size() < file_bytes) {
        filler += "# What is written here is read by a parser, and by nobody else.\n";
    }
    for (int i = 0; i < files; ++i) {
        spit(repo() / "app" / ("m" + std::to_string(i) + ".py"),
             "def g" + std::to_string(i) + "(hub):\n    return hub\n" + filler);
    }
    const auto index = open();
    const auto snap = index->settle().snapshot;
    const auto env = env_of(snap);
    const auto before = snap->read_places().parses();
    const auto said = answer(env);
    EXPECT_NE(said.find("**Uses of `hub`**"), std::string::npos) << said;
    const auto parsed = (snap->read_places().parses() - before) * file_bytes;
    EXPECT_GT(parsed, 0U);
    // 1 MiB for who depends on it, 1 MiB for its uses and 256 KiB for its tests.
    EXPECT_LE(parsed, std::size_t{9} << 18);
}

} // namespace
} // namespace ulsp::test
