// A private world for one process-level test: its own HOME, cache and runtime
// directory (short, for the socket path limit), so a daemon it starts is its
// own and is stopped on the way out.
#ifndef ULSP_TESTS_ENGINE_DAEMON_DAEMON_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_DAEMON_DAEMON_FIXTURE_HPP

#include "../core/temp_dir.hpp"
#include "process.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>
#include <signal.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <string>

namespace ulsp::test {

class DaemonWorld : public testing::Test {
protected:
    DaemonWorld() {
        // A child that died makes a write fail (EPIPE) instead of killing the
        // test before it can report — and print the daemon log below.
        ::signal(SIGPIPE, SIG_IGN);
        std::string pattern = (std::filesystem::temp_directory_path() / "ulsp-rt-XXXXXX").string();
        EXPECT_NE(::mkdtemp(pattern.data()), nullptr);
        runtime_ = pattern;
        std::filesystem::create_directories(home());
    }

    ~DaemonWorld() override {
        if (HasFailure()) {
            // The daemon's stderr is /dev/null: its log is the only witness.
            std::ifstream log(cache() / "ulsp" / "daemon.log");
            std::cerr << "--- daemon.log ---\n";
            if (log.peek() != std::ifstream::traits_type::eof()) {
                std::cerr << log.rdbuf(); // an empty rdbuf would set failbit on cerr
            }
            std::cerr << "--- end daemon.log ---\n";
        }
        stop_daemon();
        std::error_code ec;
        std::filesystem::remove_all(runtime_, ec);
    }

    DaemonWorld(const DaemonWorld&) = delete;
    DaemonWorld& operator=(const DaemonWorld&) = delete;
    DaemonWorld(DaemonWorld&&) = delete;
    DaemonWorld& operator=(DaemonWorld&&) = delete;

    std::filesystem::path home() const { return scratch_.path() / "home"; }

    std::filesystem::path cache() const { return home() / "cache"; }

    std::filesystem::path repo(const std::string& name) const { return scratch_.path() / name; }

    std::filesystem::path socket() const {
        return runtime_ / "ulsp" / (std::to_string(::getuid()) + ".sock");
    }

    std::map<std::string, std::string> env() const {
        auto e = extra_env_;
        e["HOME"] = home().string();
        e["XDG_CACHE_HOME"] = cache().string();
        e["XDG_RUNTIME_DIR"] = runtime_.string();
        e["ULSP_MAX_THREADS"] = "4";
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
        Session s;
        s.process = no_daemon ? ulsp({"serve", "--mcp", "--no-daemon"}, cwd)
                              : ulsp({"serve", "--mcp"}, cwd);
        s.client = std::make_unique<McpClient>(*s.process);
        s.client->initialize();
        return s;
    }

    /// The daemon's pid from `ulsp daemon status`; 0 when none runs.
    pid_t daemon_pid() const {
        const auto status = ulsp({"daemon", "status"}, home());
        std::string text;
        while (const auto line = status->read_line(std::chrono::seconds{10})) {
            text += *line + "\n";
        }
        status->wait();
        const std::string pid = field(text, "pid");
        return pid.empty() ? 0 : static_cast<pid_t>(std::stol(pid));
    }

    /// Running, not a zombie waiting for a reaper (the daemon is re-parented).
    static bool alive(pid_t pid) {
        if (pid <= 0 || ::kill(pid, 0) != 0) {
            return false;
        }
        std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
        std::string pid_field;
        std::string comm;
        char state = '?';
        stat >> pid_field >> comm >> state;
        return state != 'Z';
    }

    void stop_daemon() const {
        const pid_t pid = daemon_pid();
        if (pid == 0) {
            return;
        }
        ulsp({"daemon", "stop"}, home())->wait();
        if (!wait_until([&] { return !alive(pid); }, std::chrono::seconds{20})) {
            ::kill(pid, SIGKILL);
        }
    }

    std::map<std::string, std::string> extra_env_;
    TempDir scratch_;
    std::filesystem::path runtime_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_DAEMON_DAEMON_FIXTURE_HPP
