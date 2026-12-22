// libFuzzer: arbitrary bytes -> frame decoder -> dispatcher -> MCP or LSP
// front-end. The first byte picks the protocol; the rest is the wire stream.
// Anything but a clean ProtocolError from the decoder is a finding: a crash,
// a sanitizer report, a hang, or an escaped exception.
#include "engine/core/clock.hpp"
#include "engine/core/interactive_pool.hpp"
#include "engine/core/log.hpp"
#include "engine/lsp/server.hpp"
#include "engine/mcp/server.hpp"
#include "engine/mcp/tools.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/transport/framing.hpp"

#include <cstddef>
#include <cstdint>
#include <future>
#include <optional>
#include <string>
#include <string_view>

namespace {

using ulsp::rpc::Protocol;

/// Shared across inputs: threads are expensive to start per input.
ulsp::core::InteractivePool& pool() {
    static ulsp::core::InteractivePool instance(2);
    return instance;
}

const ulsp::core::FakeClock& clock() {
    static const ulsp::core::FakeClock instance;
    return instance;
}

ulsp::core::Logger& logger() {
    static ulsp::core::Logger instance = [] {
        ulsp::core::LogConfig config;
        config.min_level = ulsp::core::LogLevel::error; // stderr; -close_fd_mask=2 hides it
        return ulsp::core::Logger(config, clock());
    }();
    return instance;
}

void run(Protocol protocol, std::string_view stream) {
    ulsp::rpc::Dispatcher dispatcher(protocol, pool(), [](const std::string&) {}, logger());
    std::optional<ulsp::mcp::McpServer> mcp;
    std::optional<ulsp::lsp::LspServer> lsp;
    if (protocol == Protocol::mcp) {
        ulsp::mcp::ToolRegistry tools;
        tools.add(ulsp::mcp::status_tool(clock()));
        mcp.emplace(dispatcher, std::move(tools));
    } else {
        lsp.emplace(dispatcher, std::vector<ulsp::lsp::LanguageTier>{});
    }
    ulsp::transport::FrameDecoder decoder(protocol == Protocol::lsp
                                              ? ulsp::transport::Framing::content_length
                                              : ulsp::transport::Framing::newline,
                                          std::size_t{1} << 20);
    decoder.feed(stream);
    try {
        while (auto body = decoder.next()) {
            dispatcher.receive(*body);
        }
    } catch (const ulsp::core::ProtocolError&) {
        return; // the connection would close here; the servers drain on scope exit
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const std::string_view bytes(reinterpret_cast<const char*>(data), size);
    run((static_cast<unsigned char>(bytes.front()) & 1U) != 0 ? Protocol::mcp : Protocol::lsp,
        bytes.substr(1));
    return 0;
}
