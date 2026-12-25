// The shared daemon's rendezvous (ADR 0013): where it listens, and the one
// line each side says before the stream becomes plain LSP or MCP.
//
//   $XDG_RUNTIME_DIR/ulsp/            0700 (else <tmp>/ulsp-<uid>/)
//     <uid>.sock      the listening socket, 0600 — never a TCP port
//     <uid>.lock      held by the live daemon for its whole life
//     <uid>.spawn     held by a shim while it spawns one
//   \\.\pipe\ulsp-<user>              Windows: a named pipe, owner-only DACL
//
// Handshake, one line each way, then the client's protocol bytes:
//   client: `ulsp/1 hello <version> <lsp|mcp|control> <cwd>`
//   daemon: `ulsp/1 ok <version> <pid>` or `ulsp/1 mismatch <version> <pid>`
// On mismatch the daemon stops listening and drains (its sessions finish);
// the client spawns a daemon of its own version. Exact match only: a new session
// is served by the version that was started for it.
//
//   client: `ulsp/1 resume <version> mcp <cwd>`
// A session that outlived its daemon (relay.hpp): a daemon of any version takes it. After
// an update the shim is the old binary, and the daemon it finds the new one.
//
// The daemon ends a session with its exit code (`encode_ending`), which the shim
// takes for its own: an editor sees what a server on its own stdio would have said. A
// stream that closes without one is a daemon that is gone, and an MCP session is not.
//
// So all of this is between two versions: `resume`, its reply, one JSON-RPC message a line,
// and the ending. What a released shim says and reads must stay (units_test.cpp).
#ifndef ULSP_ENGINE_DAEMON_PROTOCOL_HPP
#define ULSP_ENGINE_DAEMON_PROTOCOL_HPP

#include "engine/core/error.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::daemon {

struct DaemonPaths {
    std::filesystem::path dir;
    std::filesystem::path socket;
    std::filesystem::path instance_lock;
    std::filesystem::path spawn_lock;
};

/// `runtime_dir`: $XDG_RUNTIME_DIR (nullopt or relative: the temp directory
/// fallback). Pure: creates nothing.
DaemonPaths daemon_paths(const std::optional<std::string>& runtime_dir, std::uint64_t uid,
                         const std::filesystem::path& temp_dir);

/// From this process's environment.
DaemonPaths daemon_paths_from_environment();

enum class ClientKind : std::uint8_t { lsp, mcp, control };

std::string_view to_string(ClientKind kind) noexcept;

struct Hello {
    std::string version;
    ClientKind kind = ClientKind::mcp;
    std::filesystem::path cwd;
    /// The session began at another daemon, which is gone.
    bool resumes = false;
};

struct Reply {
    bool ok = false;
    std::string version;
    std::int64_t pid = 0;
};

/// The handshake line, newline-terminated. Throws InvariantError for a cwd
/// holding a newline (it could not be read back).
std::string encode(const Hello& hello);
std::string encode(const Reply& reply);

/// One line without its newline; a ProtocolError names what is wrong.
core::Result<Hello> parse_hello(std::string_view line);
core::Result<Reply> parse_reply(std::string_view line);

/// The last bytes of a session: a NUL, `exit_code`, a newline. No message holds a NUL
/// (JSON escapes it), so the shim passes on at once whatever comes before one.
std::string encode_ending(int exit_code);

/// The shim's side of it: tells the client's bytes from the ending.
class SessionEnd {
public:
    /// The part of `bytes`, the next ones the daemon sent, that is the client's.
    std::string_view take(std::string_view bytes);

    /// Nullopt while the ending has not come whole. A daemon that closes without one died, or
    /// leaves the session to the next.
    std::optional<int> exit_code() const;

private:
    std::optional<std::string> ending_; // from its NUL on
};

/// The longest handshake line either side accepts.
inline constexpr std::size_t max_handshake_line = 8192;

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_DAEMON_PROTOCOL_HPP
