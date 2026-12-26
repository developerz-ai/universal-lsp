// A private world for one process-level test: its own HOME, cache and runtime
// directory (short, for the socket path limit), so a daemon it starts is its
// own and is stopped on the way out.
#ifndef ULSP_TESTS_ENGINE_DAEMON_DAEMON_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_DAEMON_DAEMON_FIXTURE_HPP

#include "../core/temp_dir.hpp"
#include "daemon/socket.hpp"
#include "endpoint_dir.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/daemon/protocol.hpp"
#include "process.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>
#if !defined(_WIN32)
#include <signal.h>
#include <unistd.h>
#endif

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>

namespace ulsp::test {

/// Where a process that should have exited is: its state, and on macOS a stack
/// sample of every thread. For a failure message only.
inline std::string why_alive(long long pid) {
    const auto id = std::to_string(pid);
#if defined(_WIN32)
    const std::string command = "tasklist /V /FI \"PID eq " + id + "\" 2>&1";
#else
    std::string command = "ps -o pid,stat,command -p " + id + " 2>&1";
#if defined(__APPLE__)
    command += "; /usr/bin/sample " + id + " 1 2>&1 | head -200";
#endif
#endif
    std::string out = "--- " + command + " ---\n";
#if defined(_WIN32)
    FILE* pipe = ::_popen(command.c_str(), "r");
#else
    FILE* pipe = ::popen(command.c_str(), "r");
#endif
    if (pipe == nullptr) {
        return out + "(cannot run it)\n";
    }
    std::array<char, 4096> chunk{};
    while (const auto n = std::fread(chunk.data(), 1, chunk.size(), pipe)) {
        out.append(chunk.data(), n);
    }
#if defined(_WIN32)
    ::_pclose(pipe);
#else
    ::pclose(pipe);
#endif
    return out;
}

class DaemonWorld : public testing::Test {
protected:
    using ProcessId = decltype(std::declval<Process>().pid());

    DaemonWorld() { std::filesystem::create_directories(home()); }

    ~DaemonWorld() override {
        if (HasFailure()) {
            // The daemon's stderr is /dev/null: its log is the only witness.
            std::cerr << "--- daemon.log ---\n" << daemon_log() << "--- end daemon.log ---\n";
        }
        stop_daemon();
#if !defined(_WIN32)
        ::signal(SIGPIPE, sigpipe_);
#endif
    }

    DaemonWorld(const DaemonWorld&) = delete;
    DaemonWorld& operator=(const DaemonWorld&) = delete;
    DaemonWorld(DaemonWorld&&) = delete;
    DaemonWorld& operator=(DaemonWorld&&) = delete;

    std::filesystem::path home() const { return scratch_.path() / "home"; }

    std::filesystem::path cache() const { return home() / "cache"; }

    std::filesystem::path repo(const std::string& name) const { return scratch_.path() / name; }

    daemon::DaemonPaths paths() const {
#if defined(_WIN32)
        const std::uint64_t uid = 0;
#else
        const auto uid = static_cast<std::uint64_t>(::getuid());
#endif
        return daemon::daemon_paths(runtime_.string(), uid, runtime_);
    }

    std::filesystem::path socket() const { return paths().socket; }

    std::map<std::string, std::string> env() const {
        auto e = extra_env_;
        e["HOME"] = home().string();
        e["XDG_CACHE_HOME"] = cache().string();
        e["LOCALAPPDATA"] = cache().string();
        e["XDG_RUNTIME_DIR"] = runtime_.string();
        e.emplace("ULSP_MAX_THREADS", "4"); // unless the test says otherwise
        return e;
    }

    std::unique_ptr<Process> ulsp(const std::vector<std::string>& args,
                                  const std::filesystem::path& cwd) const {
        std::vector<std::string> argv = {ULSP_BINARY};
        argv.insert(argv.end(), args.begin(), args.end());
        return std::make_unique<Process>(argv, cwd, env());
    }

    /// A `serve --mcp` session (through the daemon unless `no_daemon`), initialized.
    struct Session {
        std::unique_ptr<Process> process;
        std::unique_ptr<McpClient> client;
    };

    Session mcp(const std::filesystem::path& cwd, bool no_daemon = false) const {
        auto s = mcp_started(cwd, no_daemon);
        s.client->initialize();
        return s;
    }

    /// The same, before its first request.
    Session mcp_started(const std::filesystem::path& cwd, bool no_daemon = false) const {
        Session s;
        s.process = no_daemon ? ulsp({"serve", "--mcp", "--no-daemon"}, cwd)
                              : ulsp({"serve", "--mcp"}, cwd);
        s.client = std::make_unique<McpClient>(*s.process);
        return s;
    }

    /// The daemon's pid from `ulsp daemon status`; 0 when none runs.
    ProcessId daemon_pid() const {
        const auto status = ulsp({"daemon", "status"}, home());
        std::string text;
        while (const auto line = status->read_line(std::chrono::seconds{10})) {
            text += *line + "\n";
        }
        status->wait();
        const std::string pid = field(text, "pid");
        return pid.empty() ? 0 : static_cast<ProcessId>(std::stoll(pid));
    }

    /// Running, not a zombie waiting for a reaper (the daemon is re-parented). One whose other
    /// threads are still on their way out is not gone: they hold its files, and so its lock.
    static bool alive(ProcessId pid) {
#if defined(_WIN32)
        const daemon::OwnedHandle process(::OpenProcess(SYNCHRONIZE, FALSE, pid));
        return process.get() != nullptr && ::WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT;
#else
        if (pid <= 0 || ::kill(pid, 0) != 0) {
            return false;
        }
        std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
        std::string pid_field;
        std::string comm;
        char state = '?';
        stat >> pid_field >> comm >> state;
        std::string field;
        for (int i = 4; i < 20; ++i) { // proc_pid_stat(5) counts from 1
            stat >> field;
        }
        int threads = 0; // the 20th
        stat >> threads;
        return state != 'Z' || threads > 1;
#endif
    }

    /// The end of what the daemon logged. A test may have put something else in its
    /// place, and /dev/full for one has no end.
    std::string daemon_log() const {
        return core::read_regular_file(cache() / "ulsp" / "daemon.log", std::size_t{64} << 10,
                                       core::Part::tail)
            .value_or("(not a regular file)\n");
    }

    /// Why `shim` has not exited: its state and that of the daemon it talks to.
    /// For a failure message only; "" once it has exited.
    static std::string why_running(Process& shim, long long daemon) {
        if (!shim.running()) {
            return {};
        }
        return "shim " + std::to_string(shim.pid()) + " still runs\n" +
               why_alive(static_cast<long long>(shim.pid())) +
               (daemon == 0 ? "no daemon start in daemon.log\n" : why_alive(daemon));
    }

    /// The same, for the daemon that started last, read from its log: asking it
    /// would wait on the very thread that may be stuck. After a handoff that is
    /// the successor: name the old daemon with the overload above.
    std::string why_running(Process& shim) const {
        std::istringstream log(daemon_log());
        const std::string marker = " (pid ";
        long long daemon = 0;
        for (std::string line; std::getline(log, line);) {
            if (const auto at = line.rfind(marker); at != std::string::npos) {
                daemon = std::strtoll(line.c_str() + at + marker.size(), nullptr, 10);
            }
        }
        return why_running(shim, daemon);
    }

    static bool terminate(ProcessId pid) {
#if defined(_WIN32)
        const daemon::OwnedHandle process(::OpenProcess(PROCESS_TERMINATE, FALSE, pid));
        return process.get() != nullptr && ::TerminateProcess(process.get(), 1) != 0;
#else
        return ::kill(pid, SIGKILL) == 0;
#endif
    }

    void stop_daemon() const {
        const ProcessId pid = daemon_pid();
        if (pid == 0) {
            return;
        }
        const auto stop = ulsp({"daemon", "stop"}, home());
        (void)stop->read_line(std::chrono::seconds{10});
        (void)stop->wait(std::chrono::seconds{10});
        if (!wait_until([&] { return !alive(pid); }, std::chrono::seconds{20})) {
            (void)terminate(pid);
        }
    }

    std::map<std::string, std::string> extra_env_;
    TempDir scratch_;
    EndpointDir endpoint_;
    const std::filesystem::path& runtime_ = endpoint_.path();
#if !defined(_WIN32)

private:
    // A child that died makes a write fail (EPIPE) instead of killing the test before it can
    // report and print the log. Put back after it: other tests share the process.
    void (*const sigpipe_)(int) = ::signal(SIGPIPE, SIG_IGN);
#endif
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_DAEMON_DAEMON_FIXTURE_HPP
