#include "engine/core/error.hpp"
#include "engine/rpc/session.hpp"

#include <gtest/gtest.h>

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

} // namespace
