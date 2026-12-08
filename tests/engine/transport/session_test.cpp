// End to end, in-process: a whole runner session over a socketpair — framing,
// Asio I/O, dispatcher, workers and front-end — with nothing spawned.
#include "engine/core/handles.hpp"
#include "engine/lsp/server.hpp"
#include "engine/mcp/server.hpp"
#include "engine/mcp/tools.hpp"
#include "engine/rpc/json.hpp"
#include "engine/runner/runner.hpp"
#include "engine/transport/framing.hpp"

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

using ulsp::core::UniqueFd;
using ulsp::rpc::JsonDoc;
using ulsp::rpc::Protocol;
using ulsp::transport::encode_frame;
using ulsp::transport::FrameDecoder;
using ulsp::transport::Framing;

/// The protocol servers alone (the engine without an index): what this suite pins.
class BareFrontEnd final : public ulsp::runner::FrontEnd {
public:
    BareFrontEnd(ulsp::rpc::Dispatcher& dispatcher, const ulsp::core::Clock& clock) {
        if (dispatcher.protocol() == Protocol::mcp) {
            ulsp::mcp::ToolRegistry tools;
            tools.add(ulsp::mcp::status_tool(clock));
            mcp_.emplace(dispatcher, std::move(tools));
        } else {
            lsp_.emplace(dispatcher, std::vector<ulsp::lsp::LanguageTier>{});
        }
    }

private:
    std::optional<ulsp::mcp::McpServer> mcp_;
    std::optional<ulsp::lsp::LspServer> lsp_;
};

struct Outcome {
    int exit_code = -1;
    std::vector<std::string> messages;
};

/// Writes `input` and EOF to a socketpair, serves it on this thread, then
/// collects every framed message the session wrote back.
Outcome serve(Protocol protocol, const std::string& input) {
    std::array<int, 2> fds{};
    EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()), 0);
    UniqueFd client(fds[0]);
    UniqueFd server(fds[1]);
    EXPECT_EQ(::write(client.get(), input.data(), input.size()),
              static_cast<ssize_t>(input.size()));
    EXPECT_EQ(::shutdown(client.get(), SHUT_WR), 0);

    ulsp::core::FakeClock clock;
    ulsp::core::LogConfig quiet;
    quiet.min_level = ulsp::core::LogLevel::error;
    ulsp::core::Logger log(quiet, clock);

    Outcome outcome;
    outcome.exit_code = ulsp::runner::run_session(
        protocol, server.get(), server.get(), log, [&clock](ulsp::rpc::Dispatcher& dispatcher) {
            return std::make_unique<BareFrontEnd>(dispatcher, clock);
        });
    server = UniqueFd{}; // last writer gone: the client reads to EOF

    FrameDecoder decoder(protocol == Protocol::lsp ? Framing::content_length : Framing::newline);
    std::array<char, 4096> buffer{};
    for (;;) {
        const ssize_t got = ::read(client.get(), buffer.data(), buffer.size());
        if (got <= 0) {
            break;
        }
        decoder.feed(std::string_view{buffer.data(), static_cast<std::size_t>(got)});
        while (auto body = decoder.next()) {
            outcome.messages.push_back(std::move(*body));
        }
    }
    EXPECT_FALSE(decoder.has_partial());
    return outcome;
}

std::string lines(const std::vector<std::string>& messages) {
    std::string out;
    for (const std::string& message : messages) {
        out += encode_frame(Framing::newline, message);
    }
    return out;
}

std::string frames(const std::vector<std::string>& messages) {
    std::string out;
    for (const std::string& message : messages) {
        out += encode_frame(Framing::content_length, message);
    }
    return out;
}

std::int64_t id_of(const std::string& message) {
    return JsonDoc::parse(message).root().require("id").as_int();
}

const std::string mcp_initialize =
    R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})";
const std::string mcp_initialized = R"({"jsonrpc":"2.0","method":"notifications/initialized"})";

TEST(EngineSession, McpOverASocketAnswersEveryRequestThenExitsOnEof) {
    std::vector<std::string> input = {mcp_initialize, mcp_initialized,
                                      R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})"};
    for (int id = 3; id < 40; ++id) { // still in flight on workers when EOF arrives
        input.push_back(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) +
                        R"(,"method":"tools/call","params":{"name":"status"}})");
    }
    const Outcome outcome = serve(Protocol::mcp, lines(input));
    EXPECT_EQ(outcome.exit_code, 0);
    ASSERT_EQ(outcome.messages.size(), 39U);
    EXPECT_EQ(id_of(outcome.messages[0]), 1);
    std::int64_t sum = 0;
    for (const std::string& message : outcome.messages) {
        EXPECT_EQ(message.find("\"error\""), std::string::npos) << message;
        sum += id_of(message);
    }
    EXPECT_EQ(sum, 39 * 40 / 2);
}

TEST(EngineSession, LspShutdownExitIsExitCodeZero) {
    const Outcome outcome = serve(
        Protocol::lsp,
        frames(
            {R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"capabilities":{"general":{"positionEncodings":["utf-8"]}}}})",
             R"({"jsonrpc":"2.0","method":"initialized","params":{}})",
             R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///a","languageId":"c","version":1,"text":"int x;"}}})",
             R"({"jsonrpc":"2.0","id":2,"method":"shutdown"})",
             R"({"jsonrpc":"2.0","method":"exit"})",
             R"({"jsonrpc":"2.0","id":3,"method":"shutdown"})"})); // after exit: dropped
    EXPECT_EQ(outcome.exit_code, 0);
    ASSERT_EQ(outcome.messages.size(), 2U);
    EXPECT_NE(outcome.messages[0].find(R"("positionEncoding":"utf-8")"), std::string::npos);
    EXPECT_EQ(outcome.messages[1], R"({"jsonrpc":"2.0","id":2,"result":null})");
}

TEST(EngineSession, LspEofWithoutShutdownIsExitCodeOne) {
    const Outcome outcome = serve(
        Protocol::lsp, frames({R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})"}));
    EXPECT_EQ(outcome.exit_code, 1);
    EXPECT_EQ(outcome.messages.size(), 1U);
}

TEST(EngineSession, AMalformedFrameEndsTheSessionWithExitCodeOne) {
    const Outcome outcome =
        serve(Protocol::lsp, "Content-Length: nope\r\n\r\n{}" +
                                 frames({R"({"jsonrpc":"2.0","id":1,"method":"initialize"})"}));
    EXPECT_EQ(outcome.exit_code, 1);
    EXPECT_TRUE(outcome.messages.empty());
}

TEST(EngineSession, AnEmptyInputIsACleanMcpExit) {
    const Outcome outcome = serve(Protocol::mcp, "");
    EXPECT_EQ(outcome.exit_code, 0);
    EXPECT_TRUE(outcome.messages.empty());
}

} // namespace
