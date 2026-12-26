// What a scan for a name answers about files saved a moment ago, before and after the second
// look at them (engine/src/workspace/look_again.cpp): after it they stay closed, and a write
// that shows in neither size nor mtime is in the answer whenever it came.
#include "../workspace/fake_watcher.hpp"
#include "../workspace/saved_files.hpp"
#include "index/known_words.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>

namespace ulsp::test {
namespace {

using namespace std::chrono_literals;

constexpr int files = 40;
constexpr std::string_view no_use = "def g(plugin):\n    return plugin.off\n";
constexpr std::string_view new_use = "def g(plugin):\n    return plugin.run\n";
static_assert(no_use.size() == new_use.size());

class NameSaved : public NameUses {
protected:
    void TearDown() override { index_.reset(); } // it uses these two to its end

    static std::string path(int file) { return "app/m" + std::to_string(file) + ".py"; }

    /// Indexed in the moment they were saved, by a watcher that tells of what the test does.
    void save_and_index() {
        fs::remove_all(repo());
        spit(repo() / "app/conf.py", "def run():\n    return 1\n");
        for (int file = 0; file < files; ++file) {
            spit(repo() / path(file), std::string(no_use));
        }
        auto with_clock = options();
        with_clock.clock = &wall_;
        with_clock.watcher = [this](const fs::path&) { return fake_watcher(kernel_); };
        index_ = open(std::move(with_clock));
        snap_ = index_->settle().snapshot;
        ASSERT_TRUE(snap_->status().reconciled);
        ASSERT_EQ(snap_->status().pending, 0U);
    }

    void look_again() {
        while (index_->look_again()) {
        }
        snap_ = index_->snapshot();
    }

    indexer::NameScan by_words() const {
        return {.root = repo(), .limit = 50, .indexed_words = true};
    }

    std::size_t opened() const {
        indexer::KnownWords known(*snap_, by_words(), {"run"});
        std::size_t out = 0;
        for (std::uint32_t file = 0; file < snap_->files().size(); ++file) {
            out += known.may_have_one(file) ? 1U : 0U;
        }
        EXPECT_EQ(opened_for("app/conf.py:run", by_words()), out) << "the scan asks nobody else";
        return out;
    }

    std::set<std::string> used_in() const {
        std::set<std::string> out;
        const auto uses = indexer::unexplained_uses(*snap_, node("app/conf.py:run"), by_words());
        EXPECT_TRUE(uses.complete);
        for (const auto& use : uses.unexplained) {
            out.insert(snap_->files()[use.file]->path);
        }
        return out;
    }

    WallClock wall_;
    FakeKernel kernel_;
};

TEST_F(NameSaved, OnceLookedAtAgainTheyStayClosed) {
    save_and_index();
    EXPECT_EQ(opened(), files + 1U) << "saved a moment ago: a stat proves nothing";
    EXPECT_TRUE(snap_->status().whole()) << "but nothing is pending";
    look_again();
    EXPECT_EQ(opened(), files + 1U) << "that moment is not over";
    const auto epoch = snap_->status().epoch;
    wall_.pass(1min);
    look_again();
    EXPECT_LE(opened(), 3U) << "1 of 41 files has it, and 1 in 50 is opened for nothing";
    EXPECT_EQ(snap_->status().epoch, epoch);
    EXPECT_EQ(index_->settle().snapshot->status().epoch, epoch);
}

TEST_F(NameSaved, AWriteThatShowsInNoStatIsInTheAnswerWheneverItCame) {
    save_and_index();
    const auto write = [&](int file) {
        save_unseen(repo() / path(file), std::string(new_use));
        return path(file);
    };
    std::set<std::string> written{write(1)};
    EXPECT_EQ(used_in(), written) << "within the window";
    wall_.pass(1min);
    written.insert(write(2));
    EXPECT_EQ(used_in(), written) << "before the second look";
    look_again();
    EXPECT_EQ(used_in(), written) << "the second look found both";
    EXPECT_LE(opened(), 5U) << "or this shows nothing: every file is opened";
    written.insert(write(3));
    EXPECT_EQ(used_in(), written) << "after it";
    wall_.pass(1h);
    look_again();
    EXPECT_EQ(used_in(), written) << "an hour later, told of by nobody";
    const auto epoch = snap_->status().epoch;
    snap_ = index_->settle().snapshot;
    EXPECT_GT(snap_->status().epoch, epoch) << "what it found is taken in as a change";
    EXPECT_LE(opened(), 5U);
    EXPECT_EQ(used_in(), std::set<std::string>{path(3)}) << "still told of by nobody";
    const auto edges = listed("app/conf.py:run"); // the other two are indexed now
    EXPECT_TRUE(edges.contains(path(1) + ":2") && edges.contains(path(2) + ":2"));
}

// A burst of saves goes on while an older file is proven: the debouncer still holds it.
TEST_F(NameSaved, AProofCutsNoBurstShort) {
    save_and_index();
    wall_.pass(1min);
    spit(repo() / path(1), std::string(new_use) + "\n");
    kernel_.path(path(1));
    index_->pump_events(0ms);
    const auto epoch = index_->snapshot()->status().epoch;
    look_again();
    EXPECT_EQ(snap_->status().epoch, epoch);
    EXPECT_EQ(snap_->status().pending, 0U);
    EXPECT_LE(opened(), 5U) << "the others are proven";
    wall_.pass(1min);
    index_->pump_events(0ms);
    EXPECT_EQ(index_->snapshot()->status().pending, 1U);
}

TEST_F(NameSaved, WithTheClockSetBackTheyAreOpenedAgain) {
    save_and_index();
    wall_.pass(1min);
    look_again();
    ASSERT_LE(opened(), 3U);
    wall_.set_back(59s);
    index_->pump_events(0ms);
    snap_ = index_->snapshot();
    EXPECT_EQ(opened(), files + 1U);
    wall_.pass(1min);
    look_again();
    EXPECT_LE(opened(), 3U);
}

} // namespace
} // namespace ulsp::test
