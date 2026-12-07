// The protocol lifecycle of one client session, as a pure state machine.
//
// LSP 3.17: uninitialized -> (initialize answered) initializing -> (initialized)
// running -> (shutdown) shut_down -> (exit) exited. Before `initialize`, a request
// is answered ServerNotInitialized and a notification dropped — except `exit`.
// After `shutdown`, a request is InvalidRequest. The exit code is 0 only when
// `shutdown` came before `exit` (or before EOF).
//
// MCP: uninitialized -> (initialize answered) initializing ->
// (notifications/initialized) running. `ping` is legal in every phase. There is
// no shutdown: closing stdin ends the session (MCP stdio transport).
//
// Touched only by the I/O thread: admission happens at decode, and the methods
// that move the phase run there (rpc::Exec::io_thread).
#ifndef ULSP_ENGINE_RPC_SESSION_HPP
#define ULSP_ENGINE_RPC_SESSION_HPP

#include <array>
#include <cstdint>
#include <string_view>

namespace ulsp::rpc {

enum class Protocol : std::uint8_t { lsp, mcp };

std::string_view to_string(Protocol protocol) noexcept;

enum class Phase : std::uint8_t { uninitialized, initializing, running, shut_down, exited };

std::string_view to_string(Phase phase) noexcept;

/// What the dispatcher does with an incoming message, before any lookup.
enum class Admission : std::uint8_t {
    dispatch,
    not_initialized,     // a request before `initialize`
    already_initialized, // a second `initialize`
    after_shutdown,      // a request after LSP `shutdown`
    drop,                // a notification the phase ignores
};

class Lifecycle {
public:
    explicit Lifecycle(Protocol protocol) noexcept : protocol_(protocol) {}

    Protocol protocol() const noexcept { return protocol_; }

    Phase phase() const noexcept { return phase_; }

    Admission admit(std::string_view method, bool is_request) const noexcept;

    /// `initialize` was answered successfully. Throws `InvariantError` unless
    /// uninitialized — admission rejects a second `initialize` before this.
    void initialize_answered();
    /// The client's `initialized` notification. A stray one in any other phase
    /// is ignored, as LSP and MCP both leave it without a response.
    void initialized() noexcept;
    /// LSP `shutdown`. Throws `InvariantError` for MCP, which has none.
    void shutdown();
    void exit() noexcept;

    bool shutdown_requested() const noexcept { return shutdown_requested_; }

    /// The process exit code this session ends with (LSP 3.17 `exit`).
    int exit_code() const noexcept;

private:
    Protocol protocol_;
    Phase phase_ = Phase::uninitialized;
    bool shutdown_requested_ = false;
};

/// MCP protocol revisions this server speaks, newest first. Recorded with the
/// reasons in docs/engine/mcp.md; adding one means reading its changelog.
inline constexpr std::array<std::string_view, 3> mcp_protocol_versions{
    "2025-11-25",
    "2025-06-18",
    "2025-03-26",
};

/// The revision to answer `initialize` with: the client's when supported,
/// else our newest — the client then decides whether to disconnect (MCP lifecycle).
std::string_view negotiate_mcp_version(std::string_view requested) noexcept;

} // namespace ulsp::rpc

#endif // ULSP_ENGINE_RPC_SESSION_HPP
