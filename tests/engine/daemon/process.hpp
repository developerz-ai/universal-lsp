// The built `ulsp` binary as a child process with piped stdio, and a scripted
// MCP client over it. The tests launch our own binary; the binary itself
// launches nothing but its daemon (ADR 0013).
#ifndef ULSP_TESTS_ENGINE_DAEMON_PROCESS_HPP
#define ULSP_TESTS_ENGINE_DAEMON_PROCESS_HPP

#include "engine/rpc/json.hpp"

#if defined(_WIN32)
#include "process_win.hpp"
#else
#include <fcntl.h>
#include <gtest/gtest.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <crt_externs.h>
#endif

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if !defined(__APPLE__)
extern char** environ;
#endif

namespace ulsp::test {

class ProcessPipe {
public:
    ProcessPipe() {
        if (::pipe(fds_.data()) != 0) {
            throw std::system_error(errno, std::system_category(), "pipe");
        }
        for (int fd : fds_) {
            const int flags = ::fcntl(fd, F_GETFD);
            if (flags < 0 || ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) < 0) {
                const int saved = errno;
                ::close(fds_[0]);
                ::close(fds_[1]);
                throw std::system_error(saved, std::system_category(), "fcntl FD_CLOEXEC");
            }
        }
    }

    ~ProcessPipe() {
        for (int fd : fds_) {
            if (fd >= 0) {
                ::close(fd);
            }
        }
    }

    ProcessPipe(const ProcessPipe&) = delete;
    ProcessPipe& operator=(const ProcessPipe&) = delete;
    ProcessPipe(ProcessPipe&&) = delete;
    ProcessPipe& operator=(ProcessPipe&&) = delete;

    int operator[](std::size_t end) const { return fds_[end]; }

    int release(std::size_t end) { return std::exchange(fds_[end], -1); }

private:
    std::array<int, 2> fds_{-1, -1};
};

class ProcessTransport {
public:
    /// Runs `args` (args[0] is the program) in `cwd` with this process's
    /// environment plus `env` (a value of "" removes the variable).
    ProcessTransport(const std::vector<std::string>& args, const std::filesystem::path& cwd,
                     const std::map<std::string, std::string>& env) {
        std::map<std::string, std::string> vars;
#if defined(__APPLE__)
        char** system_env = *_NSGetEnviron();
#else
        char** system_env = environ;
#endif
        for (char** e = system_env; *e != nullptr; ++e) {
            const std::string kv(*e);
            const auto eq = kv.find('=');
            vars[kv.substr(0, eq)] = eq == std::string::npos ? "" : kv.substr(eq + 1);
        }
        for (const auto& [k, v] : env) {
            if (v.empty()) {
                vars.erase(k);
            } else {
                vars[k] = v;
            }
        }
        std::vector<std::string> flat;
        flat.reserve(vars.size());
        for (const auto& [k, v] : vars) {
            flat.push_back(k);
            flat.back().append("=").append(v);
        }
        std::vector<char*> envp;
        envp.reserve(flat.size() + 1);
        for (auto& s : flat) {
            envp.push_back(s.data());
        }
        envp.push_back(nullptr);
        std::vector<std::string> argv_s = args;
        std::vector<char*> argv;
        argv.reserve(argv_s.size() + 1);
        for (auto& a : argv_s) {
            argv.push_back(a.data());
        }
        argv.push_back(nullptr);
        // pipe2 is Linux-only. pipe + F_SETFD/FD_CLOEXEC is portable and
        // marks both ends close-on-exec before the fork below.
        ProcessPipe in;
        ProcessPipe out;
        const std::string dir = cwd.string();
        pid_ = ::fork();
        if (pid_ < 0) {
            throw std::system_error(errno, std::system_category(), "fork");
        }
        if (pid_ == 0) {
            ::dup2(in[0], 0);
            ::dup2(out[1], 1);
            if (::chdir(dir.c_str()) != 0) {
                ::_exit(126);
            }
            ::execve(argv[0], argv.data(), envp.data());
            ::_exit(127);
        }
        in_ = in.release(1);
        out_ = out.release(0);
    }

    ~ProcessTransport() {
        close_input();
        if (out_ >= 0) {
            ::close(out_);
        }
        if (running()) {
            ::kill(pid_, SIGKILL);
            int status = 0;
            ::waitpid(pid_, &status, 0);
        }
    }

    ProcessTransport(const ProcessTransport&) = delete;
    ProcessTransport& operator=(const ProcessTransport&) = delete;
    ProcessTransport(ProcessTransport&&) = delete;
    ProcessTransport& operator=(ProcessTransport&&) = delete;

    pid_t pid() const noexcept { return pid_; }

    void write(const std::string& bytes) {
        std::string_view rest = bytes;
        while (!rest.empty()) {
            const ssize_t put = ::write(in_, rest.data(), rest.size());
            ASSERT_GT(put, 0) << "child stdin closed";
            rest.remove_prefix(static_cast<std::size_t>(put));
        }
    }

    void close_input() {
        if (in_ >= 0) {
            ::close(in_);
            in_ = -1;
        }
    }

    bool running() {
        if (exited_) {
            return false;
        }
        int status = 0;
        const pid_t r = ::waitpid(pid_, &status, WNOHANG);
        if (r == pid_) {
            exited_ = true;
            status_ = status;
        }
        return !exited_;
    }

    /// Waits for exit; the exit code, or -1 on timeout or a signal.
    int wait(std::chrono::milliseconds timeout = std::chrono::seconds{60}) {
        const auto until = std::chrono::steady_clock::now() + timeout;
        while (running()) {
            if (std::chrono::steady_clock::now() >= until) {
                return -1;
            }
            std::array<pollfd, 1> none{};
            ::poll(none.data(), 0, 5);
        }
        return WIFEXITED(status_) ? WEXITSTATUS(status_) : -1;
    }

    std::size_t read(std::span<char> buffer, std::chrono::steady_clock::time_point until) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            until - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            return 0;
        }
        pollfd p{out_, POLLIN, 0};
        if (::poll(&p, 1, static_cast<int>(left.count())) <= 0) {
            return 0;
        }
        const ssize_t got = ::read(out_, buffer.data(), buffer.size());
        return got <= 0 ? 0 : static_cast<std::size_t>(got);
    }

private:
    pid_t pid_ = -1;
    int in_ = -1;
    int out_ = -1;
    bool exited_ = false;
    int status_ = 0;
};

} // namespace ulsp::test
#endif

namespace ulsp::test {

/// One common pipe-buffering layer over the platform's child process.
class Process : private ProcessTransport {
public:
    using ProcessTransport::close_input;
    using ProcessTransport::pid;
    using ProcessTransport::ProcessTransport;
    using ProcessTransport::running;
    using ProcessTransport::wait;
    using ProcessTransport::write;

    /// The next `\n`-terminated line of stdout; nullopt at EOF or timeout.
    std::optional<std::string> read_line(std::chrono::milliseconds timeout = std::chrono::seconds{
                                             60}) {
        return read_until("\n", timeout);
    }

    /// Bytes up to and including `delimiter`, without it.
    std::optional<std::string> read_until(std::string_view delimiter,
                                          std::chrono::milliseconds timeout) {
        const auto until = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            if (const auto at = buffer_.find(delimiter); at != std::string::npos) {
                std::string line = buffer_.substr(0, at);
                buffer_.erase(0, at + delimiter.size());
                return line;
            }
            if (!fill(until)) {
                return std::nullopt;
            }
        }
    }

    /// Exactly `n` bytes of stdout.
    std::optional<std::string> read_bytes(std::size_t n, std::chrono::milliseconds timeout) {
        const auto until = std::chrono::steady_clock::now() + timeout;
        while (buffer_.size() < n) {
            if (!fill(until)) {
                return std::nullopt;
            }
        }
        std::string out = buffer_.substr(0, n);
        buffer_.erase(0, n);
        return out;
    }

private:
    bool fill(std::chrono::steady_clock::time_point until) {
        std::array<char, 65536> chunk{};
        const auto got = read(chunk, until);
        buffer_.append(chunk.data(), got);
        return got != 0;
    }

    std::string buffer_;
};

/// A scripted MCP client over a Process (newline-delimited JSON-RPC).
class McpClient {
public:
    explicit McpClient(Process& process) : process_(process) {}

    void initialize() {
        call_raw("initialize", R"({"protocolVersion":"2025-06-18","capabilities":{}})");
        process_.write(R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
                       "\n");
    }

    /// `tools/call`; the text of the result ("" with a failure recorded).
    std::string tool(const std::string& name, const std::string& arguments = "{}") {
        const std::string result =
            call_raw("tools/call", R"({"name":")" + name + R"(","arguments":)" + arguments + "}");
        if (result.empty()) {
            return {};
        }
        const auto doc = rpc::JsonDoc::parse(result);
        const auto content = doc.root().require("result").require("content").elements();
        EXPECT_FALSE(doc.root().require("result").require("isError").as_bool()) << result;
        return content.empty() ? std::string()
                               : std::string(content[0].require("text").as_string());
    }

    /// `settle` until it reports `status: ok` (each call is bounded at 8 s by
    /// the tool's contract); the last answer.
    std::string settle(const std::string& arguments = R"({"timeout_ms":8000})") {
        constexpr int max_calls = 40;
        std::string text;
        for (int i = 0; i < max_calls; ++i) {
            text = tool("settle", arguments);
            if (text.empty() || text.starts_with("status: ok\n")) {
                break;
            }
        }
        return text;
    }

    /// The raw response line to a request. `id_override` lets a caller keep
    /// using the same ids when it retries a call across a daemon restart.
    /// `timeout` bounds the wait: an empty answer means no answer came.
    std::string call_raw(const std::string& method, const std::string& params,
                         const std::optional<std::string>& id_override = std::nullopt,
                         std::chrono::milliseconds timeout = std::chrono::seconds{60}) {
        const std::string id = id_override.value_or(std::to_string(++next_id_));
        process_.write(R"({"jsonrpc":"2.0","id":)" + id + R"(,"method":")" + method +
                       R"(","params":)" + params + "}\n");
        for (;;) {
            const auto line = process_.read_line(timeout);
            if (!line) {
                return {};
            }
            if (line->find(R"("id":)" + id + ",") != std::string::npos) {
                return *line;
            }
        }
    }

private:
    Process& process_;
    int next_id_ = 0;
};

/// The value of `key: value` in a status-like text block; "" when absent.
/// A `settle` answer that says every file on disk is indexed.
inline bool settled(const std::string& text) {
    return text.starts_with("status: ok\n") && text.find("\nindex: epoch ") != std::string::npos &&
           text.find(" · pending 0 files\n") != std::string::npos;
}

inline std::string field(const std::string& text, const std::string& key) {
    const std::string needle = key + ": ";
    const auto at = text.find(needle);
    if (at == std::string::npos) {
        return {};
    }
    const auto end = text.find('\n', at);
    return text.substr(at + needle.size(), end - at - needle.size());
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_DAEMON_PROCESS_HPP
