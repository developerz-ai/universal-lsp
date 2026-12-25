// What `init` says while it works: to a person on a terminal, and to nobody else.
#include "cli/progress_line.hpp"
#include "cli_fixture.hpp"

namespace ulsp::test {
namespace {

using cli::ProgressLine;
using std::chrono::milliseconds;

TEST(CliProgressLine, IsWrittenOverAndLeavesNothing) {
    std::ostringstream err;
    core::FakeClock clock;
    {
        ProgressLine line(err, clock);
        line.files(1, 200);
        EXPECT_EQ(err.str(), "") << "what is done at once shows nothing";
        clock.advance(ProgressLine::interval);
        line.files(100, 200);
        line.files(101, 200);
        EXPECT_EQ(err.str(), "\rindexing: 100 of 200 files");
        clock.advance(ProgressLine::interval);
        line.files(200, 200);
    }
    const std::string last = "indexing: 200 of 200 files, now what they refer to";
    EXPECT_EQ(err.str(), "\rindexing: 100 of 200 files\r" + last + "\r" +
                             std::string(last.size(), ' ') + "\r");
}

TEST(CliProgressLine, AShorterLineCoversALongerOne) {
    std::ostringstream err;
    core::FakeClock clock;
    ProgressLine line(err, clock);
    clock.advance(ProgressLine::interval);
    line.files(10, 10);
    clock.advance(ProgressLine::interval);
    err.str({});
    line.files(1, 10);
    const std::string before = "indexing: 10 of 10 files, now what they refer to";
    const std::string now = "indexing: 1 of 10 files";
    EXPECT_EQ(err.str(), "\r" + now + std::string(before.size() - now.size(), ' '));
}

/// Each look at it is a second later.
class HurriedClock final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::time_point{std::chrono::seconds(++looks_)};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return std::chrono::system_clock::now();
    }

private:
    mutable std::atomic<int> looks_{0};
};

class CliProgress : public CliFixture {
protected:
    std::string err_of(const std::vector<std::string_view>& args, bool terminal) const {
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const HurriedClock clock;
        const cli::CliEnv env{repo(), cache_env(), in, out, err, clock, {}, {home(), {}}, terminal};
        EXPECT_EQ(cli::run(args, env), cli::Exit::ok) << err.str();
        return err.str();
    }
};

TEST_F(CliProgress, OnlyATerminalIsToldAndNeverUnderJson) {
    EXPECT_EQ(err_of({"index", "--rebuild"}, false), "");
    EXPECT_EQ(err_of({"index", "--rebuild", "--json"}, true), "");
    const auto told = err_of({"index", "--rebuild"}, true);
    EXPECT_NE(told.find("\rindexing: 1 of "), std::string::npos) << told;
    EXPECT_TRUE(told.ends_with(" \r")) << told;
}

// It has no deadline, so a person has to see that it goes on. By this clock the 8 s of the other
// answers are over at the eighth look.
TEST_F(CliProgress, ASearchForAllThatNothingUsesIsShownAndEnds) {
    spit(repo() / "pkg/unused.py", "def helper():\n    return 1\n");
    ASSERT_EQ(err_of({"index", "--rebuild"}, false), "");
    const auto told = err_of({"map", "--mode", "unreferenced"}, true);
    EXPECT_NE(told.find("\rlooking for names: "), std::string::npos) << told;
    EXPECT_TRUE(told.ends_with(" \r")) << told;
    EXPECT_EQ(err_of({"map", "--mode", "unreferenced"}, false), "");
    EXPECT_EQ(err_of({"map", "--mode", "unreferenced", "--json"}, true), "");
}

} // namespace
} // namespace ulsp::test
