// One request that fails is that request's failure. `ulsp daemon status --json` once met a
// path that is no UTF-8: what the JSON writer threw went through the asio handler out of
// io_context::run(), and the daemon ended with every session it was serving.
#include "../core/temp_dir.hpp"
#include "daemon/control_response.hpp"
#include "daemon/event_loop.hpp"
#include "engine/core/error.hpp"

#include <asio/post.hpp>
#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace ulsp;

std::string throws() {
    throw core::InvariantError("test", "no answer", "none");
}

// What a person reads has units; what a program reads (`--json`) has the plain numbers.
TEST(EngineDaemonControlAnswer, ThePageOfNumbersIsForAPerson) {
    const daemon::detail::Stats stats{
        {"pid", std::int64_t{2'663'110}},          {"anon_rss", std::int64_t{249'856}},
        {"mapped_rss", std::int64_t{3} << 29},     {"context_switches", std::int64_t{46'217}},
        {"idle_exit_ms", std::int64_t{1'800'000}}, {"at_rest", false}};
    EXPECT_EQ(daemon::detail::stats_text(stats),
              "pid: 2663110\nanon_rss: 244.0 KiB\nmapped_rss: 1.5 GiB\n"
              "context_switches: 46,217\nidle_exit: 30m\nat_rest: false\n");
    EXPECT_EQ(daemon::detail::stats_text({{"memory_budget", std::int64_t{2} << 30}}),
              "memory_budget: 2.0 GiB\n");
    EXPECT_EQ(daemon::detail::stats_text({{"idle_exit_ms", std::int64_t{0}}}),
              "idle_exit: never\n");
    EXPECT_EQ(daemon::detail::stats_json(stats),
              R"({"pid":2663110,"anon_rss":249856,"mapped_rss":1610612736,)"
              R"("context_switches":46217,"idle_exit_ms":1800000,"at_rest":false})");
}

TEST(EngineDaemonHandlerFailure, TheOtherHandlersStillRun) {
    const test::TempDir scratch;
    const core::SystemClock clock;
    core::LogConfig config;
    config.file = scratch.path() / "daemon.log";
    asio::io_context io;
    std::vector<std::string> ran;
    {
        core::Logger log(config, clock);
        asio::post(io, [&] { ran.emplace_back("before"); });
        asio::post(io, [] { throws(); });
        asio::post(io, [&] { ran.emplace_back("after"); });
        asio::post(io, [] { throw std::runtime_error("of any kind"); });
        daemon::detail::run_handlers(io, log);
    }
    EXPECT_EQ(ran, (std::vector<std::string>{"before", "after"}));
    std::ostringstream logged;
    logged << std::ifstream(config.file).rdbuf();
    EXPECT_NE(logged.str().find("no answer"), std::string::npos) << logged.str();
    EXPECT_NE(logged.str().find("of any kind"), std::string::npos) << logged.str();
}

TEST(EngineDaemonHandlerFailure, AControlCommandAnswersWhyItCannot) {
    EXPECT_EQ(daemon::detail::control_text("status", [] { return std::string("fine"); }), "fine");

    const auto text = daemon::detail::control_text("status", throws);
    EXPECT_TRUE(text.starts_with(daemon::detail::control_error)) << text;
    EXPECT_NE(text.find("no answer"), std::string::npos) << text;

    const auto json = daemon::detail::control_text("status --json", throws);
    const auto doc = rpc::JsonDoc::parse(json); // `error` borrows from it
    const auto error = doc.root().require("error").as_string();
    EXPECT_NE(error.find("no answer"), std::string_view::npos) << json;
}

} // namespace
