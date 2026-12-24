// `ulsp path`: one shape for every --k, and a search cut short is no verdict.
#include "cli_fixture.hpp"

#include <atomic>
#include <chrono>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliPath : public CliFixture {
protected:
    void SetUp() override { ASSERT_EQ(run({"init"}).exit, Exit::ok); }
};

// One route or several: the same `paths[]`, so a script reads both alike.
TEST_F(CliPath, PathAnswersTheSameShapeForEveryK) {
    spit(repo() / "pkg/kpaths.py", "def kp_target():\n    return 1\n\n\n"
                                   "def kp_short():\n    return kp_target()\n\n\n"
                                   "def kp_long():\n    return kp_short()\n\n\n"
                                   "def kp_top():\n    kp_short()\n    return kp_long()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto several = run({"path", "kp_top", "kp_target", "--k", "3"});
    EXPECT_EQ(several.exit, Exit::ok) << several.err;
    EXPECT_NE(several.out.find("2 paths from kp_top to kp_target (2, 3 hops); "
                               "no other within 6 hops"),
              std::string::npos)
        << several.out;
    EXPECT_NE(several.out.find("path 2: 3 hops\n"), std::string::npos) << several.out;

    const auto lengths = [&](std::vector<std::string_view> args) {
        args.push_back("--json");
        const auto data = run(args).json().root().require("data");
        EXPECT_EQ(data.require("found").as_bool(), !data.require("paths").elements().empty());
        std::vector<std::int64_t> out;
        for (const auto& path : data.require("paths").elements()) {
            const auto nodes = path.require("nodes").elements();
            EXPECT_EQ(nodes.size(), path.require("hops").as_uint32() + 1U);
            EXPECT_FALSE(nodes.front().field("edge").present()) << "nothing leads to the first";
            EXPECT_EQ(nodes.back().require("edge").as_string(), "calls");
            out.push_back(path.require("hops").as_int());
        }
        return out;
    };
    using Hops = std::vector<std::int64_t>;
    EXPECT_EQ(lengths({"path", "kp_top", "kp_target"}), Hops{2});
    EXPECT_EQ(lengths({"path", "kp_top", "kp_target", "--k", "3"}), (Hops{2, 3}));
    EXPECT_EQ(lengths({"path", "kp_target", "kp_top"}), Hops{});
    EXPECT_EQ(lengths({"path", "kp_target", "kp_top", "--k", "3"}), Hops{});
    const auto far = run({"path", "kp_top", "kp_target", "--max-hops", "1"});
    EXPECT_EQ(far.exit, Exit::verdict_false);
    EXPECT_NE(far.out.find("is 2 hops, over --max-hops 1"), std::string::npos) << far.out;

    EXPECT_EQ(run({"path", "kp_target", "kp_top", "--k", "3"}).exit, Exit::verdict_false);
    EXPECT_EQ(run({"path", "no_such_symbol", "kp_top", "--k", "3"}).exit, Exit::verdict_false);
    EXPECT_EQ(run({"path", "kp_top", "kp_target", "--k", "6"}).exit, Exit::usage);
    EXPECT_EQ(run({"path", "kp_top", "kp_target", "--k", "0"}).exit, Exit::usage);
}

/// A day passes between any two readings.
class DayPerReading final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::time_point{std::chrono::hours(24) * ++readings_};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return std::chrono::system_clock::now();
    }

private:
    mutable std::atomic<int> readings_ = 0;
};

// Out of time with no route: neither "there is one" nor "there is none".
TEST_F(CliPath, APathSearchCutShortIsNoVerdict) {
    const DayPerReading clock;
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const cli::CliEnv env{repo(), cache_env(), in, out, err, clock};
    const std::vector<std::string_view> args{"path", "defaults", "src/main.ts:main", "--k", "3"};
    EXPECT_EQ(cli::run(args, env), Exit::internal) << out.str();
    EXPECT_NE(err.str().find("was found or ruled out"), std::string::npos) << err.str();
}

} // namespace
} // namespace ulsp::test
