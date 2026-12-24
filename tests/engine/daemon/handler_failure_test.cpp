// One request that fails is that request's failure. `ulsp daemon status --json` once met a
// path that is no UTF-8: what the JSON writer threw went through the asio handler out of
// io_context::run(), and the daemon ended with every session it was serving.
#include "../core/temp_dir.hpp"
#include "daemon/control_response.hpp"
#include "daemon/event_loop.hpp"
#include "engine/core/error.hpp"

#include <asio/post.hpp>
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace ulsp;

std::string throws() {
    throw core::InvariantError("test", "no answer", "none");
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
