#include "engine/core/error.hpp"
#include "engine/rpc/session.hpp"
#include "engine/runner/command_line.hpp"

#include <gtest/gtest.h>

#include <string_view>
#include <vector>

namespace {

using ulsp::rpc::Admission;
using ulsp::rpc::Lifecycle;
using ulsp::rpc::Phase;
using ulsp::rpc::Protocol;

TEST(EngineLifecycle, LspFullHandshake) {
    Lifecycle life(Protocol::lsp);
    EXPECT_EQ(life.admit("initialize", true), Admission::dispatch);
    EXPECT_EQ(life.admit("textDocument/hover", true), Admission::not_initialized);
    EXPECT_EQ(life.admit("textDocument/didOpen", false), Admission::drop);
    EXPECT_EQ(life.admit("exit", false), Admission::dispatch);

    life.initialize_answered();
    EXPECT_EQ(life.phase(), Phase::initializing);
    EXPECT_EQ(life.admit("initialize", true), Admission::already_initialized);
    EXPECT_EQ(life.admit("textDocument/hover", true), Admission::dispatch);
    life.initialized();
    EXPECT_EQ(life.phase(), Phase::running);

    life.shutdown();
    EXPECT_EQ(life.admit("textDocument/hover", true), Admission::after_shutdown);
    EXPECT_EQ(life.admit("textDocument/didOpen", false), Admission::drop);
    EXPECT_EQ(life.admit("exit", false), Admission::dispatch);
    life.exit();
    EXPECT_EQ(life.admit("exit", false), Admission::drop);
    EXPECT_EQ(life.exit_code(), 0);
}

TEST(EngineLifecycle, LspExitWithoutShutdownIsExitCodeOne) {
    Lifecycle life(Protocol::lsp);
    life.initialize_answered();
    life.exit();
    EXPECT_EQ(life.exit_code(), 1);
}

TEST(EngineLifecycle, McpPingIsAlwaysAllowedAndThereIsNoShutdown) {
    Lifecycle life(Protocol::mcp);
    EXPECT_EQ(life.admit("ping", true), Admission::dispatch);
    EXPECT_EQ(life.admit("tools/list", true), Admission::not_initialized);
    EXPECT_EQ(life.admit("notifications/initialized", false), Admission::drop);
    life.initialize_answered();
    EXPECT_EQ(life.admit("tools/list", true), Admission::dispatch);
    EXPECT_EQ(life.admit("initialize", true), Admission::already_initialized);
    EXPECT_THROW(life.shutdown(), ulsp::core::InvariantError);
    EXPECT_EQ(life.exit_code(), 0);
}

TEST(EngineLifecycle, InitializeAnsweredTwiceIsABug) {
    Lifecycle life(Protocol::lsp);
    life.initialize_answered();
    EXPECT_THROW(life.initialize_answered(), ulsp::core::InvariantError);
}

// ---- ulsp command line ------------------------------------------------------

using ulsp::runner::Command;
using ulsp::runner::parse_command_line;

ulsp::core::Result<Command> parse(std::vector<std::string_view> args) {
    return parse_command_line(args);
}

TEST(EngineCommandLine, ParsesTheRunnerCommands) {
    EXPECT_EQ(parse({"--version"}).value().kind, Command::Kind::version);
    EXPECT_EQ(parse({"--help"}).value().kind, Command::Kind::help);

    const Command mcp = parse({"serve", "--mcp", "--no-daemon"}).value();
    EXPECT_EQ(mcp.kind, Command::Kind::serve);
    EXPECT_EQ(mcp.protocol, Protocol::mcp);
    EXPECT_TRUE(mcp.no_daemon);

    const Command lsp = parse({"serve", "--no-daemon", "--lsp"}).value();
    EXPECT_EQ(lsp.protocol, Protocol::lsp);
    EXPECT_FALSE(parse({"serve", "--lsp"}).value().no_daemon);
}

TEST(EngineCommandLine, BadUsageIsAConfigError) {
    for (const auto& args : std::vector<std::vector<std::string_view>>{
             {},
             {"frobnicate"},
             {"serve"},
             {"serve", "--lsp", "--mcp"},
             {"serve", "--mcp", "--port=1"},
             {"--version", "extra"},
         }) {
        const auto parsed = parse(args);
        ASSERT_FALSE(parsed.has_value());
        EXPECT_EQ(parsed.error().code(), ulsp::core::ErrorCode::config);
    }
}

} // namespace
