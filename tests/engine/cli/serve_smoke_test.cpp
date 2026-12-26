// CLI smoke: runs the built `ulsp serve --<protocol> --no-daemon` with a
// scripted stdin, then checks the answers and that the process ended by itself
// (stdin EOF for MCP, `exit` for LSP) with exit code 0. The test launches our
// own binary and nothing else — no cmake, no shell — so it runs in the
// toolchain-free sandbox (`bin/qa sandbox`).
#include "../core/temp_dir.hpp"
#include "../daemon/endpoint_dir.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/syscall.h>
#endif
#if defined(__APPLE__)
#include <crt_externs.h>
#endif

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct Outcome {
    std::string out;
    std::string err;
    int exit_code = -1;
    bool timed_out = false;
};

/// Owns both ends of a pipe; closes what is still open.
struct Pipe {
    int fd[2]{-1, -1};

    Pipe() {
        // pipe2 is Linux-only; pipe + F_SETFD/FD_CLOEXEC is the portable
        // equivalent and closes the descriptors before any fork or exec.
        if (::pipe(fd) != 0) {
            throw std::system_error(errno, std::system_category(), "pipe");
        }
        for (int end : {0, 1}) {
            const int flags = ::fcntl(fd[end], F_GETFD);
            if (flags < 0 || ::fcntl(fd[end], F_SETFD, flags | FD_CLOEXEC) < 0) {
                const int saved = errno;
                ::close(fd[0]);
                ::close(fd[1]);
                fd[0] = fd[1] = -1;
                throw std::system_error(saved, std::system_category(), "fcntl FD_CLOEXEC");
            }
        }
    }

    ~Pipe() {
        close_end(0);
        close_end(1);
    }

    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;
    Pipe(Pipe&&) = delete;
    Pipe& operator=(Pipe&&) = delete;

    void close_end(int end) {
        if (fd[end] >= 0) {
            ::close(fd[end]);
            fd[end] = -1;
        }
    }
};

/// Runs `argv` in `cwd` with `env_extra` added, feeding `input`; kills it
/// after `timeout`. Only async-signal-safe calls between fork and exec.
Outcome spawn(const std::vector<std::string>& argv, const fs::path& cwd,
              const std::vector<std::string>& env_extra, const std::string& input,
              std::chrono::seconds timeout) {
    std::vector<std::string> env_strings(env_extra);
#if defined(__APPLE__)
    char** env = *_NSGetEnviron();
#else
    char** env = environ;
#endif
    for (char** e = env; *e != nullptr; ++e) {
        env_strings.emplace_back(*e);
    }
    std::vector<char*> envp;
    for (auto& s : env_strings) {
        envp.push_back(s.data());
    }
    envp.push_back(nullptr);
    std::vector<std::string> args(argv);
    std::vector<char*> argp;
    for (auto& s : args) {
        argp.push_back(s.data());
    }
    argp.push_back(nullptr);
    const std::string dir = cwd.string();

    Pipe in;
    Pipe out;
    Pipe err;
    const pid_t pid = ::fork();
    if (pid < 0) {
        throw std::system_error(errno, std::system_category(), "fork");
    }
    if (pid == 0) {
        if (::chdir(dir.c_str()) != 0 || ::dup2(in.fd[0], STDIN_FILENO) < 0 ||
            ::dup2(out.fd[1], STDOUT_FILENO) < 0 || ::dup2(err.fd[1], STDERR_FILENO) < 0) {
            ::_exit(127);
        }
        ::execve(argp[0], argp.data(), envp.data());
        ::_exit(127);
    }
    in.close_end(0);
    out.close_end(1);
    err.close_end(1);
    // The scripts are a few hundred bytes: far below the pipe buffer, so the
    // write cannot block on a child that is not reading yet.
    EXPECT_EQ(::write(in.fd[1], input.data(), input.size()), static_cast<ssize_t>(input.size()));
    in.close_end(1); // EOF

    Outcome result;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    std::vector<char> buffer(4096);
    while (out.fd[0] >= 0 || err.fd[0] >= 0) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            result.timed_out = true;
            ::kill(pid, SIGKILL);
            break;
        }
        pollfd fds[2]{{out.fd[0], POLLIN, 0}, {err.fd[0], POLLIN, 0}};
        if (::poll(fds, 2, static_cast<int>(left.count())) < 0 && errno != EINTR) {
            throw std::system_error(errno, std::system_category(), "poll");
        }
        for (int i = 0; i < 2; ++i) {
            if ((fds[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
                continue;
            }
            Pipe& pipe = i == 0 ? out : err;
            const ssize_t n = ::read(pipe.fd[0], buffer.data(), buffer.size());
            if (n <= 0) {
                pipe.close_end(0);
            } else {
                (i == 0 ? result.out : result.err)
                    .append(buffer.data(), static_cast<std::size_t>(n));
            }
        }
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return result;
}

std::string lsp_frame(const std::string& body) {
    return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

/// `ulsp serve --<protocol> --no-daemon` in a scratch directory; the MCP
/// server looks for an index (and writes its log) under the cache home,
/// never the user's.
Outcome serve(const std::string& protocol, const std::string& input) {
    const ulsp::test::TempDir dir;
    fs::create_directory(dir.path() / "cwd");
    return spawn({ULSP_BINARY, "serve", "--" + protocol, "--no-daemon"}, dir.path() / "cwd",
                 {"XDG_CACHE_HOME=" + (dir.path() / "xdg").string()}, input,
                 std::chrono::seconds(30));
}

void expect_contains(const Outcome& r, const std::string& needle) {
    EXPECT_NE(r.out.find(needle), std::string::npos)
        << "stdout lacks " << needle << "\n--- stdout\n"
        << r.out << "\n--- stderr\n"
        << r.err;
}

TEST(ServeSmoke, McpAnswersAndExitsOnEof) {
    const Outcome r = serve(
        "mcp",
        R"j({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"smoke","version":"1"}}})j"
        "\n"
        R"j({"jsonrpc":"2.0","method":"notifications/initialized"})j"
        "\n"
        R"j({"jsonrpc":"2.0","id":2,"method":"tools/list"})j"
        "\n"
        R"j({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"status","arguments":{}}})j"
        "\n");
    ASSERT_FALSE(r.timed_out) << r.err;
    ASSERT_EQ(r.exit_code, 0) << r.out << "\n--- stderr\n" << r.err;
    expect_contains(r, R"j({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-06-18")j");
    expect_contains(r, R"j("serverInfo":{"name":"ulsp")j");
    expect_contains(r, R"j("id":2,"result":{"tools":[{"name":"explore")j");
    expect_contains(r, R"j({"name":"status",)j");
    // Status names no workspace, so it loads none: the process alone (ADR 0015).
    expect_contains(r, R"j("id":3,"result":{"content":[{"type":"text","text":"status: ok)j");
    expect_contains(r, "uptime: ");
    expect_contains(r, "workspaces: 0");
    EXPECT_EQ(std::ranges::count(r.out, '\n'), 3) << r.out;
}

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr int handshake_scale = 10;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
constexpr int handshake_scale = 10;
#else
constexpr int handshake_scale = 1;
#endif
#else
constexpr int handshake_scale = 1;
#endif

// dz contract #10: a warm handshake within 1 s, the process start included (dz
// itself gives up at 30 s). The whole run is timed — spawn, answer, exit on
// EOF — so the bound is on more than the handshake. The best of three: one
// slow spawn on a loaded machine is the scheduler's, three are ours.
TEST(ServeSmoke, AWarmMcpHandshakeIsWithinASecond) {
    const ulsp::test::TempDir dir;
    const fs::path repo = dir.path() / "repo";
    fs::create_directory(repo);
    dir.write("repo/main.py", "def main():\n    return 1\n");
    const std::vector<std::string> env{"XDG_CACHE_HOME=" + (dir.path() / "xdg").string()};
    const Outcome init =
        spawn({ULSP_BINARY, "init", "--no-marker"}, repo, env, "", std::chrono::seconds(30));
    ASSERT_EQ(init.exit_code, 0) << init.err;

    auto best = std::chrono::steady_clock::duration::max();
    for (int run = 0; run < 3; ++run) {
        const auto start = std::chrono::steady_clock::now();
        const Outcome r = spawn(
            {ULSP_BINARY, "serve", "--mcp", "--no-daemon"}, repo, env,
            R"j({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"smoke","version":"1"}}})j"
            "\n",
            std::chrono::seconds(30));
        best = std::min(best, std::chrono::steady_clock::now() - start);
        ASSERT_FALSE(r.timed_out) << r.err;
        expect_contains(r, R"j("serverInfo":{"name":"ulsp")j");
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(best).count();
    RecordProperty("handshake_ms", std::to_string(ms));
    EXPECT_LE(ms, 1000 * handshake_scale);
}

// The daemon's own error went to /dev/null, and its client waited ten seconds for a socket.
TEST(ServeSmoke, ACacheThatCannotBeWrittenEndsServeAtOnceWithTheFix) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes everywhere";
    }
    const ulsp::test::TempDir dir;
    const ulsp::test::EndpointDir run; // macOS names no socket under its long temporary directory
    const fs::path closed = dir.path() / "closed";
    fs::create_directory(dir.path() / "repo");
    fs::create_directory(closed);
    fs::permissions(closed, fs::perms::owner_read | fs::perms::owner_exec);
    const Outcome r =
        spawn({ULSP_BINARY, "serve", "--mcp"}, dir.path() / "repo",
              {"XDG_CACHE_HOME=" + closed.string(), "XDG_RUNTIME_DIR=" + run.path().string()}, "",
              std::chrono::seconds(30));
    fs::permissions(closed, fs::perms::owner_all);
    ASSERT_FALSE(r.timed_out) << r.err;
    EXPECT_EQ(r.exit_code, 2) << r.err;
    EXPECT_NE(r.err.find("cannot create cache directory '" + (closed / "ulsp").string() + "'"),
              std::string::npos)
        << r.err;
    EXPECT_NE(r.err.find("make '" + closed.string() + "' writable, or set XDG_CACHE_HOME"),
              std::string::npos)
        << r.err;
    EXPECT_EQ(r.err.find("did not listen"), std::string::npos) << r.err;
}

TEST(ServeSmoke, LspNegotiatesAndExitsOnExit) {
    const Outcome r = serve(
        "lsp",
        lsp_frame(
            R"j({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"capabilities":{"general":{"positionEncodings":["utf-16","utf-8"]}}}})j") +
            lsp_frame(R"j({"jsonrpc":"2.0","method":"initialized","params":{}})j") +
            lsp_frame(R"j({"jsonrpc":"2.0","id":2,"method":"shutdown"})j") +
            lsp_frame(R"j({"jsonrpc":"2.0","method":"exit"})j"));
    ASSERT_FALSE(r.timed_out) << r.err;
    ASSERT_EQ(r.exit_code, 0) << r.out << "\n--- stderr\n" << r.err;
    expect_contains(r, R"j("positionEncoding":"utf-8")j");
    expect_contains(r, R"j({"jsonrpc":"2.0","id":2,"result":null})j");
}

/// Owns a forked child: kills and reaps it when the scope ends, so a failed
/// ASSERT between the fork and the planned kill cannot leak the process.
struct ReapOnExit {
    pid_t pid = -1;

    explicit ReapOnExit(pid_t child) : pid(child) {}

    ReapOnExit(const ReapOnExit&) = delete;
    ReapOnExit& operator=(const ReapOnExit&) = delete;
    ReapOnExit(ReapOnExit&&) = delete;
    ReapOnExit& operator=(ReapOnExit&&) = delete;

    /// SIGKILL and wait; idempotent.
    void kill_and_reap() {
        if (pid <= 0) {
            return;
        }
        ::kill(pid, SIGKILL);
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        pid = -1;
    }

    ~ReapOnExit() { kill_and_reap(); }
};

/// Wait for a descriptor to become readable without extending the deadline on EINTR.
int wait_readable(int fd, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    pollfd event{fd, POLLIN, 0};
    for (;;) {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        const auto delay = std::max(remaining, std::chrono::milliseconds::zero());
        const int result = ::poll(&event, 1, static_cast<int>(delay.count()));
        if (result >= 0 || errno != EINTR) {
            return result;
        }
    }
}

#if defined(__linux__)
/// Bind the runner's identity while its helper parent still holds its PID.
struct RunnerFd {
    explicit RunnerFd(pid_t pid) : fd(static_cast<int>(::syscall(SYS_pidfd_open, pid, 0))) {}

    ~RunnerFd() {
        if (fd >= 0) {
            // Safe even after the runner exits and another process takes its PID.
            ::syscall(SYS_pidfd_send_signal, fd, SIGKILL, nullptr, 0);
            ::close(fd);
        }
    }

    RunnerFd(const RunnerFd&) = delete;
    RunnerFd& operator=(const RunnerFd&) = delete;
    RunnerFd(RunnerFd&&) = delete;
    RunnerFd& operator=(RunnerFd&&) = delete;

    const int fd;
};
#endif

// dz contract #8: a runner whose parent dies exits even though its stdin is
// still open — a CI sandbox killed mid-job must not leave an orphan behind.
// The test holds the runner's stdin open after it kills the helper that
// started it, so EOF cannot be what ends it.
TEST(ServeSmoke, McpRunnerExitsWhenItsParentDies) {
    const ulsp::test::TempDir dir;
    fs::create_directory(dir.path() / "cwd");
    const std::string cwd = (dir.path() / "cwd").string();
    std::vector<std::string> strings{ULSP_BINARY, "serve", "--mcp", "--no-daemon",
                                     "XDG_CACHE_HOME=" + (dir.path() / "xdg").string()};
    char* argp[] = {strings[0].data(), strings[1].data(), strings[2].data(), strings[3].data(),
                    nullptr};
    char* envp[] = {strings[4].data(), nullptr};

    Pipe in;
    Pipe out;
    Pipe pids;
    ReapOnExit parent{::fork()};
    ASSERT_GE(parent.pid, 0);
    if (parent.pid == 0) {
        const pid_t runner = ::fork();
        if (runner == 0) {
            if (::chdir(cwd.c_str()) != 0 || ::dup2(in.fd[0], STDIN_FILENO) < 0 ||
                ::dup2(out.fd[1], STDOUT_FILENO) < 0) {
                ::_exit(127);
            }
            ::execve(argp[0], argp, envp);
            ::_exit(127);
        }
        // The parent holds nothing: the runner's liveness is all its pipes say.
        const bool sent =
            ::write(pids.fd[1], &runner, sizeof runner) == static_cast<ssize_t>(sizeof runner);
        for (int fd : {in.fd[0], in.fd[1], out.fd[0], out.fd[1], pids.fd[0], pids.fd[1]}) {
            ::close(fd);
        }
        if (!sent || runner < 0) {
            ::_exit(1);
        }
        ::pause(); // until the test kills it
        ::_exit(0);
    }
    in.close_end(0);
    out.close_end(1);
    pids.close_end(1);
    pid_t runner = -1;
    ASSERT_EQ(::read(pids.fd[0], &runner, sizeof runner), static_cast<ssize_t>(sizeof runner));
    ASSERT_GT(runner, 0);
#if defined(__linux__)
    // The helper never reaps the runner and stays alive until after this open.
    const RunnerFd process(runner);
    ASSERT_GE(process.fd, 0) << "pidfd_open: " << std::strerror(errno);
#endif

    // Reads until `until` arrives or `limit` passes.
    std::string got;
    const auto read_for = [&](std::chrono::seconds limit, const std::string& until) {
        const auto deadline = std::chrono::steady_clock::now() + limit;
        std::vector<char> buffer(4096);
        while (got.find(until) == std::string::npos) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            pollfd fd{out.fd[0], POLLIN, 0};
            if (left.count() <= 0 || ::poll(&fd, 1, static_cast<int>(left.count())) == 0) {
                return;
            }
            const ssize_t n = ::read(out.fd[0], buffer.data(), buffer.size());
            if (n <= 0) {
                return;
            }
            got.append(buffer.data(), static_cast<std::size_t>(n));
        }
    };

    // An answer means the runner is up and its parent watch armed.
    const std::string init =
        R"j({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"smoke","version":"1"}}})j"
        "\n";

    // A runner that died before reading would make this write raise SIGPIPE and
    // kill the test before ReapOnExit runs: ignore it here, so EPIPE fails the
    // assertion instead and scope cleanup reaps the helper.
    struct IgnoreSigpipe {
        struct sigaction previous {};

        IgnoreSigpipe() {
            struct sigaction ignore {};

            ignore.sa_handler = SIG_IGN;
            // macOS SDK defines sigemptyset as a macro, so it cannot be ::-qualified.
            sigemptyset(&ignore.sa_mask);
            ::sigaction(SIGPIPE, &ignore, &previous);
        }

        ~IgnoreSigpipe() { ::sigaction(SIGPIPE, &previous, nullptr); }

        IgnoreSigpipe(const IgnoreSigpipe&) = delete;
        IgnoreSigpipe& operator=(const IgnoreSigpipe&) = delete;
        IgnoreSigpipe(IgnoreSigpipe&&) = delete;
        IgnoreSigpipe& operator=(IgnoreSigpipe&&) = delete;
    };

    {
        const IgnoreSigpipe guard;
        const ssize_t wrote = ::write(in.fd[1], init.data(), init.size());
        ASSERT_EQ(wrote, static_cast<ssize_t>(init.size()))
            << "write to the runner failed: " << std::strerror(errno);
    }
    read_for(std::chrono::seconds(30), R"("id":1,"result")");
    ASSERT_NE(got.find(R"("id":1,"result")"), std::string::npos) << got;
#if defined(__linux__)
    ASSERT_EQ(wait_readable(process.fd, std::chrono::seconds(0)), 0)
        << "the runner died before its parent did";
#endif
    parent.kill_and_reap();
#if defined(__linux__)
    EXPECT_EQ(wait_readable(process.fd, std::chrono::seconds(10)), 1)
        << "the runner did not exit within 10 s of losing its parent\n"
        << got;
#else
    // The runner owns the only stdout writer. EOF is observable without
    // signalling a numeric PID that may now belong to a different process.
    ASSERT_EQ(wait_readable(out.fd[0], std::chrono::seconds(10)), 1);
    char byte = 0;
    EXPECT_EQ(::read(out.fd[0], &byte, 1), 0);
#endif
}

} // namespace
