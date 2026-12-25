// A file changed while no process ran, in a way that neither its size nor its mtime shows: the
// next one finds it. And what a one-shot index leaves for that next one: a table that proves
// the files it read, however shortly before they were saved.
#include "../workspace/saved_files.hpp"
#include "engine/cache/checkpoint.hpp"
#include "index_fixture.hpp"

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <utility>

namespace ulsp::test {
namespace {

using namespace std::chrono_literals;

constexpr const char* old_text = "def before():\n    return 1\n";
constexpr const char* new_text = "def behind():\n    return 1\n";

class UnseenChange : public IndexFixture {
protected:
    UnseenChange() {
        fs::remove_all(repo());
        spit(file(), old_text);
        spit(repo() / "app/other.py", "def other():\n    return 2\n");
    }

    fs::path file() const { return repo() / "app/m.py"; }

    /// One `ulsp sync`: a process that indexes, saves and ends.
    indexer::SettleReport sync(indexer::ExtractProgress progress = {}) {
        auto with_clock = options();
        with_clock.clock = &wall_;
        with_clock.progress = std::move(progress);
        const auto index = open(std::move(with_clock));
        auto report = index->settle();
        EXPECT_TRUE(index->complete());
        static_cast<void>(index->checkpoint());
        index->load_answers();
        report.snapshot = index->snapshot();
        return report;
    }

    static bool has(const indexer::SettleReport& report, const std::string& name) {
        return symbols(*report.snapshot).find(" " + name + " ") != std::string::npos;
    }

    /// How many files of the table on disk the next process has to read again.
    std::size_t unproven() const {
        std::size_t out = 0;
        for (const auto& row : cache::CheckpointReader(cache()).files()) {
            const auto now = workspace::detail::stat_path(repo() / row.path).value().value().stat;
            out += row.stat == now && workspace::proves(row.stat, row.verified_ns) ? 0U : 1U;
        }
        return out;
    }

    /// `chmod -R`, `chown -R`, a branch and back: every file has another stat and its old bytes.
    void touch_all() const {
        for (const auto& entry : fs::recursive_directory_iterator(repo())) {
            if (entry.is_regular_file()) {
                save_unseen(entry.path(), slurp(entry.path()));
            }
        }
    }

    WallClock wall_;
};

/// Replaces the file by another of the same size and mtime.
void move_over(const fs::path& file, const std::string& text) {
    const fs::path other = file.string() + ".other";
    in_another_moment(file, [&] {
        spit(other, text);
        fs::last_write_time(other, fs::last_write_time(file));
        fs::rename(other, file);
    });
}

TEST_F(UnseenChange, WhileNoProcessRanIsFoundByTheNext) {
    const std::map<std::string, std::function<void(const fs::path&, const std::string&)>> ways = {
        {"written, and the mtime put back", save_unseen},
        {"another file moved over it", move_over},
    };
    for (const auto& [how, change] : ways) {
        SCOPED_TRACE(how);
        spit(file(), old_text);
        wall_.pass(1h);
        ASSERT_TRUE(has(sync(), "before"));
        ASSERT_EQ(unproven(), 0U) << "or it is read whatever its stat says";
        wall_.pass(1h);
        ASSERT_EQ(sync().changed, 0U);
        change(file(), new_text);
        const auto report = sync();
        EXPECT_EQ(report.changed, 1U);
        EXPECT_TRUE(has(report, "behind"));
        EXPECT_FALSE(has(report, "before"));
    }
}

// The process ended in the moments in which a write can look the same: it proved nothing, and
// its table does not say otherwise, however late the next one starts.
TEST_F(UnseenChange, InTheMomentsAfterAProcessEndedIsFoundByTheNext) {
    ASSERT_TRUE(has(sync(), "before"));
    ASSERT_EQ(unproven(), 2U);
    std::ofstream(file(), std::ios::binary | std::ios::trunc) << new_text; // in the same tick
    wall_.pass(24h);
    EXPECT_TRUE(has(sync(), "behind"));
}

TEST_F(UnseenChange, AnIndexThatTakesLongLeavesEveryFileProven) {
    const auto report = sync([&](std::size_t, std::size_t) { wall_.pass(10s); });
    EXPECT_EQ(report.changed, 2U);
    EXPECT_EQ(unproven(), 0U);
}

// Read again and found as they were: by one process, and not by every one from then on. For a
// few files the index is not written again, that costs more than to read them.
TEST_F(UnseenChange, NoneInAWorkspaceThatWasTouchedIsReadAgainOnlyOnce) {
    wall_.pass(1h);
    sync();
    touch_all();
    wall_.pass(1h);
    EXPECT_EQ(sync().changed, 0U);
    EXPECT_EQ(unproven(), 2U) << "two files";

    for (int i = 0; i < 300; ++i) {
        spit(repo() / ("many/m" + std::to_string(i) + ".py"), "x = " + std::to_string(i) + "\n");
    }
    wall_.pass(1h);
    EXPECT_EQ(sync().changed, 300U);
    ASSERT_EQ(unproven(), 0U);
    touch_all();
    wall_.pass(1h);
    EXPECT_EQ(sync().changed, 0U);
    EXPECT_EQ(unproven(), 0U);
}

// `touch -d tomorrow`: each process reads them, and none has learned anything worth saving.
TEST_F(UnseenChange, ThatStaysUnprovenDoesNotWriteTheIndexAgainAndAgain) {
    for (int i = 0; i < 300; ++i) {
        const fs::path of_tomorrow = repo() / ("many/m" + std::to_string(i) + ".py");
        spit(of_tomorrow, "x = " + std::to_string(i) + "\n");
        fs::last_write_time(of_tomorrow, fs::file_time_type::clock::now() + 24h);
    }
    wall_.pass(1h);
    EXPECT_EQ(sync().changed, 302U);
    ASSERT_EQ(unproven(), 300U);
    const auto saved = slurp(cache() / cache::index_file);
    wall_.pass(1h);
    EXPECT_EQ(sync().changed, 0U);
    EXPECT_EQ(slurp(cache() / cache::index_file), saved);
}

TEST_F(UnseenChange, DuringALongIndexIsInWhatItLeaves) {
    std::atomic<bool> written = false;
    const auto report = sync([&](std::size_t, std::size_t) {
        wall_.pass(10s);
        if (!written.exchange(true)) {
            save_unseen(file(), new_text);
        }
    });
    EXPECT_TRUE(has(report, "behind"));
    EXPECT_FALSE(has(report, "before"));
    EXPECT_EQ(sync().changed, 0U);
}

} // namespace
} // namespace ulsp::test
