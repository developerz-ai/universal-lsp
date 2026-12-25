#include "engine/daemon/protocol.hpp"

#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view tag = "ulsp/1";

core::ProtocolError bad(std::string_view line, const std::string& problem) {
    return core::ProtocolError("daemon handshake",
                               problem + " in '" + std::string(line.substr(0, 120)) + "'",
                               "client and daemon must both be ulsp builds; restart the client");
}

/// The first `count` space-separated words, and the rest of the line after them.
bool split(std::string_view line, std::size_t count, std::vector<std::string_view>& words,
           std::string_view& rest) {
    words.clear();
    while (words.size() < count) {
        const auto space = line.find(' ');
        if (space == std::string_view::npos) {
            if (words.size() + 1 != count) {
                return false;
            }
            words.push_back(line);
            line = {};
            break;
        }
        words.push_back(line.substr(0, space));
        line.remove_prefix(space + 1);
    }
    rest = line;
    return std::ranges::none_of(words, [](std::string_view w) { return w.empty(); });
}

} // namespace

DaemonPaths daemon_paths(const std::optional<std::string>& runtime_dir, std::uint64_t uid,
                         const fs::path& temp_dir) {
    const std::string id = std::to_string(uid);
    fs::path dir = runtime_dir && fs::path(*runtime_dir).is_absolute()
                       ? fs::path(*runtime_dir) / "ulsp"
                       : temp_dir / ("ulsp-" + id);
    return {dir, dir / (id + ".sock"), dir / (id + ".lock"), dir / (id + ".spawn")};
}

DaemonPaths daemon_paths_from_environment() {
    std::optional<std::string> runtime;
    if (const char* value = std::getenv("XDG_RUNTIME_DIR"); value != nullptr && *value != '\0') {
        runtime = value;
    }
#if defined(_WIN32)
    const std::uint64_t uid = 0; // the pipe is named per user (socket.cpp); the lock files key on 0
#else
    const std::uint64_t uid = ::getuid();
#endif
    std::error_code ec;
    fs::path temp = fs::temp_directory_path(ec);
    if (ec) {
        temp = "/tmp";
    }
    return daemon_paths(runtime, uid, temp);
}

std::string_view to_string(ClientKind kind) noexcept {
    switch (kind) {
    case ClientKind::lsp:
        return "lsp";
    case ClientKind::mcp:
        return "mcp";
    case ClientKind::control:
        return "control";
    }
    return "mcp";
}

std::string encode(const Hello& hello) {
    const std::string cwd = core::path_text(hello.cwd);
    if (cwd.find('\n') != std::string::npos || hello.version.find(' ') != std::string::npos) {
        throw core::InvariantError("daemon::encode",
                                   "a newline in the cwd or a space in the version",
                                   "the handshake is one line; such a cwd cannot be sent");
    }
    return std::string(tag) + (hello.resumes ? " resume " : " hello ") + hello.version + " " +
           std::string(to_string(hello.kind)) + " " + cwd + "\n";
}

std::string encode(const Reply& reply) {
    return std::string(tag) + (reply.ok ? " ok " : " mismatch ") + reply.version + " " +
           std::to_string(reply.pid) + "\n";
}

core::Result<Hello> parse_hello(std::string_view line) {
    std::vector<std::string_view> words;
    std::string_view rest;
    if (!split(line, 4, words, rest) || words[0] != tag ||
        (words[1] != "hello" && words[1] != "resume")) {
        return core::fail(bad(line, "not a hello"));
    }
    Hello hello;
    hello.resumes = words[1] == "resume";
    hello.version = std::string(words[2]);
    if (words[3] == "lsp") {
        hello.kind = ClientKind::lsp;
    } else if (words[3] == "mcp") {
        hello.kind = ClientKind::mcp;
    } else if (words[3] == "control") {
        hello.kind = ClientKind::control;
    } else {
        return core::fail(bad(line, "unknown client kind '" + std::string(words[3]) + "'"));
    }
    hello.cwd = core::path_from_utf8(rest);
    if (rest.empty() || !hello.cwd.is_absolute()) {
        return core::fail(bad(line, "the cwd is not an absolute path"));
    }
    return hello;
}

core::Result<Reply> parse_reply(std::string_view line) {
    std::vector<std::string_view> words;
    std::string_view rest;
    if (!split(line, 4, words, rest) || !rest.empty() || words[0] != tag ||
        (words[1] != "ok" && words[1] != "mismatch")) {
        return core::fail(bad(line, "not a reply"));
    }
    Reply reply;
    reply.ok = words[1] == "ok";
    reply.version = std::string(words[2]);
    const auto pid = words[3];
    const auto [end, ec] = std::from_chars(pid.data(), pid.data() + pid.size(), reply.pid);
    if (ec != std::errc{} || end != pid.data() + pid.size()) {
        return core::fail(bad(line, "the pid is not a number"));
    }
    return reply;
}

std::string encode_ending(int exit_code) {
    return '\0' + std::to_string(exit_code) + "\n";
}

std::string_view SessionEnd::take(std::string_view bytes) {
    const auto clients = ending_ ? 0 : std::min(bytes.find('\0'), bytes.size());
    if (ending_ || clients != bytes.size()) {
        ending_ = ending_.value_or("").append(bytes.substr(clients));
    }
    return bytes.substr(0, clients);
}

std::optional<int> SessionEnd::exit_code() const {
    if (!ending_ || !ending_->ends_with('\n')) {
        return std::nullopt;
    }
    int code = 0;
    const char* const last = ending_->data() + ending_->size() - 1;
    const auto [end, ec] = std::from_chars(ending_->data() + 1, last, code);
    return ec == std::errc{} && end == last ? std::optional(code) : std::nullopt;
}

} // namespace ulsp::daemon
