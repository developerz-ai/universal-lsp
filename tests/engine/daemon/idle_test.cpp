// The daemon at rest (docs/engine/daemon.md, "Resource footprint"): freshly
// started, and again after its last workspace is evicted, it is one thread
// blocked in the kernel — no pool, no host thread, no watch, no periodic
// timer — with a small heap. And under socket activation it exits when idle
// without giving up the socket, so the manager starts it on the next connect.
//
// Wake-ups are measured over a real quiet window: there is no clock to
// inject, because what is measured is whether the process wakes at all.
#include "daemon_fixture.hpp"
#include "engine/daemon/footprint.hpp"
#include "engine/daemon/socket_activation.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using test::field;

/// The daemon's longest periodic timer is the 1 s maintenance tick
/// (DaemonConfig::maintenance); a 2.5 s window sees it fire at least twice, and
/// a 100 ms host tick ~25 times, against a budget of one context switch. Ten
/// seconds measured nothing more and cost 25 s of every run.
constexpr auto quiet_window = 2500ms;
#if !ULSP_TEST_SANITIZED // only unsanitized builds check it (see its uses)
// Owner decision 2026-12-15: at rest under ~16 MiB is acceptable; the property
// that matters is that it does not grow (RestingMemoryDoesNotGrow...).
constexpr std::uint64_t anon_budget = std::uint64_t{16} << 20;
/// What the load-and-evict cycles may add to the at-rest heap. Measured, the
/// figure after each cycle stays within 0.3 MiB of the first; a leak of 256 KiB
/// a cycle or more crosses this.
constexpr std::uint64_t growth_slack = std::uint64_t{1} << 20;
#endif
/// The I/O thread — plus, under ThreadSanitizer, the runtime's own background
/// thread, started with the process's first thread and never stopped.
#if defined(__SANITIZE_THREAD__)
constexpr std::size_t rest_threads = 2;
#else
constexpr std::size_t rest_threads = 1;
#endif

bool at_rest(const std::string& stats) {
    const std::string threads = test::field(stats, "threads");
    return test::field(stats, "at_rest") == "true" && !threads.empty() &&
           std::stoul(threads) <= rest_threads;
}

fs::path proc(pid_t pid) {
    return fs::path("/proc") / std::to_string(pid);
}

/// utime + stime, in clock ticks.
std::uint64_t cpu_ticks(pid_t pid) {
    std::ifstream stat(proc(pid) / "stat");
    std::string text((std::istreambuf_iterator<char>(stat)), std::istreambuf_iterator<char>());
    std::istringstream rest(text.substr(text.rfind(')') + 2)); // comm may hold spaces
    std::vector<std::string> fields((std::istream_iterator<std::string>(rest)),
                                    std::istream_iterator<std::string>());
    return std::stoull(fields.at(11)) + std::stoull(fields.at(12)); // fields 14 and 15
}

/// Open descriptors whose target names `kind` (e.g. "inotify").
std::size_t descriptors(pid_t pid, const std::string& kind) {
    std::size_t n = 0;
    std::error_code ec;
    for (const auto& fd : fs::directory_iterator(proc(pid) / "fd", ec)) {
        if (fs::read_symlink(fd.path(), ec).string().find(kind) != std::string::npos) {
            ++n;
        }
    }
    return n;
}

/// Mappings of files under `dir` (the cache: an evicted workspace unmaps it).
std::size_t mappings_under(pid_t pid, const fs::path& dir) {
    std::ifstream maps(proc(pid) / "maps");
    std::size_t n = 0;
    for (std::string line; std::getline(maps, line);) {
        n += line.find(dir.string()) != std::string::npos ? 1U : 0U;
    }
    return n;
}

void quiet() {
    ::poll(nullptr, 0, static_cast<int>(std::chrono::milliseconds(quiet_window).count()));
}

class DaemonIdleTest : public test::DaemonWorld {
protected:
    /// One file per language, so a session there compiles every one's queries.
    fs::path make_polyglot_repo() const {
        const fs::path poly = repo("poly");
        const std::vector<std::pair<std::string, std::string>> files{
            {"a.c", "int c1(void) { return 1; }\n"},    {"b.cpp", "int cc1() { return 1; }\n"},
            {"c.js", "function js1() { return 1; }\n"}, {"d.ts", "function ts1() { return 1; }\n"},
            {"e.tsx", "const T = () => <div/>;\n"},     {"f.py", "def py1():\n    return 1\n"},
            {"g.lua", "local function l1() end\n"},     {"h.rb", "def rb1\n  1\nend\n"},
            {"i.rs", "fn rs1() -> i32 { 1 }\n"},        {"j.go", "package p\nfunc go1() {}\n"},
            {"K.java", "class K { void j1() {} }\n"},   {"l.json", "{\"a\": 1}\n"},
            {"m.sh", "sh1() {\n  echo 1\n}\n"},         {"n.md", "# Title\n"}};
        for (const auto& [name, text] : files) {
            test::write_file(poly / name, text);
        }
        return poly;
    }

    /// A session settles `root` and leaves; returns once the daemon is at rest
    /// again, with its anonymous RSS then. nullopt: it never came to rest.
    std::optional<std::uint64_t> load_and_evict(const fs::path& root, pid_t pid) const {
        {
            auto session = mcp(root);
            EXPECT_TRUE(test::settled(session.client->settle()));
            session.process->close_input();
            EXPECT_EQ(session.process->wait(), 0);
        }
        if (!test::wait_until([&] { return at_rest(stats()); })) {
            return std::nullopt;
        }
        const auto footprint = daemon::read_footprint(proc(pid));
        return footprint ? std::optional(footprint->anon_rss) : std::nullopt;
    }

    std::string stats() const {
        const auto p = ulsp({"daemon", "stats"}, home());
        std::string text;
        while (const auto line = p->read_line(10s)) {
            text += *line + "\n";
        }
        p->wait();
        return text;
    }

    /// The footprint over a quiet window, held to the at-rest budget.
    void expect_at_rest(pid_t pid, const std::string& when) const {
        const auto before = daemon::read_footprint(proc(pid));
        const std::uint64_t cpu_before = cpu_ticks(pid);
        ASSERT_TRUE(before) << when;
        ASSERT_LE(before->threads, rest_threads) << when << ": measuring while a worker is exiting";
        quiet();
        const auto after = daemon::read_footprint(proc(pid));
        ASSERT_TRUE(after) << when << ": the daemon died";
        EXPECT_LE(after->threads, rest_threads) << when << ": only the I/O thread";
#if !defined(__SANITIZE_THREAD__) // TSan's runtime thread wakes every 100 ms by itself
        EXPECT_LE(after->context_switches - before->context_switches, 1U)
            << when << ": woke up while idle";
        EXPECT_EQ(cpu_ticks(pid), cpu_before) << when << ": used CPU while idle";
#else
        (void)cpu_before;
#endif
        EXPECT_EQ(descriptors(pid, "inotify"), 0U) << when << ": a watch outlived its workspace";
        EXPECT_EQ(mappings_under(pid, cache()), 0U) << when << ": a cache file is still mapped";
#if !ULSP_TEST_SANITIZED // a sanitizer's shadow memory is anonymous RSS of its own
        EXPECT_LE(after->anon_rss, anon_budget) << when;
#endif
        RecordProperty(when + "_anon_kib", std::to_string(after->anon_rss / 1024));
        RecordProperty(when + "_mapped_kib", std::to_string(after->mapped_rss / 1024));
        RecordProperty(when + "_threads", std::to_string(after->threads));
        RecordProperty(when + "_wakeups",
                       std::to_string(after->context_switches - before->context_switches));
    }
};

TEST_F(DaemonIdleTest, FreshAndAfterEvictionTheDaemonIsOneBlockedThreadWithASmallHeap) {
    extra_env_["ULSP_WORKSPACE_GRACE_MS"] = "50";
    extra_env_["ULSP_DAEMON_IDLE_EXIT_MS"] = "0"; // never: stays up to be measured
    test::make_chain_repo(repo("a"), "alpha", 300);
    auto daemon_process = ulsp({"daemon", "run"}, home());
    ASSERT_TRUE(test::wait_until([&] { return fs::exists(socket()); }));
    const pid_t pid = daemon_process->pid();
    // Wait for startup workers to exit before taking the context-switch
    // baseline. The sum of live threads' counters can drop when a worker exits.
    ASSERT_TRUE(test::wait_until([&] { return at_rest(stats()); })) << stats();
    expect_at_rest(pid, "fresh");

    {
        auto session = mcp(repo("a"));
        EXPECT_TRUE(test::settled(session.client->settle()));
        EXPECT_NE(session.client->tool("search", R"({"query":"alphaFn7"})").find("alphaFn7"),
                  std::string::npos);
        const std::string busy = stats();
        EXPECT_EQ(field(busy, "workspaces_loaded"), "1") << busy;
        EXPECT_NE(field(busy, "interactive_threads"), "0") << busy;
        session.process->close_input();
        EXPECT_EQ(session.process->wait(), 0);
    }
    ASSERT_TRUE(test::wait_until([&] { return at_rest(stats()); })) << stats();
    expect_at_rest(pid, "evicted");
    EXPECT_TRUE(alive(pid)) << "idle exit 0: never";

    // Every language a workspace parsed compiles its tree-sitter queries into
    // the process-wide LanguageRegistry::builtin() (8.5 MiB with 4 workers,
    // ~17 MiB with 16, pinning the heap pages of whichever worker parsed
    // first): going at rest drops them, so the budget is the same as above.
    const auto every_language = load_and_evict(make_polyglot_repo(), pid);
    ASSERT_TRUE(every_language);
#if !ULSP_TEST_SANITIZED
    EXPECT_LE(*every_language, anon_budget);
#endif
    RecordProperty("every_language_anon_kib", std::to_string(*every_language / 1024));
}

// The budget above bounds one visit; this bounds what a visit leaves behind.
// A workspace that is loaded and evicted again and again must cost the resting
// daemon nothing more each time: anything kept per load (a registry entry, a
// log, a cache that is never dropped) shows as a slope here long before it
// reaches the budget.
TEST_F(DaemonIdleTest, RestingMemoryDoesNotGrowAcrossLoadAndEvictCycles) {
    extra_env_["ULSP_WORKSPACE_GRACE_MS"] = "50";
    extra_env_["ULSP_DAEMON_IDLE_EXIT_MS"] = "0";
    const fs::path poly = make_polyglot_repo();
    auto daemon_process = ulsp({"daemon", "run"}, home());
    ASSERT_TRUE(test::wait_until([&] { return fs::exists(socket()); }));
    const pid_t pid = daemon_process->pid();

    // The first visit builds what the process keeps for good (the language
    // registry) and writes the cache: every later one is the same warm reload.
    constexpr int cycles = 5;
    std::vector<std::uint64_t> resting;
    for (int cycle = 0; cycle < cycles; ++cycle) {
        const auto anon = load_and_evict(poly, pid);
        ASSERT_TRUE(anon) << "cycle " << cycle << ": never came to rest";
        resting.push_back(*anon);
        RecordProperty("cycle_" + std::to_string(cycle) + "_anon_kib",
                       std::to_string(*anon / 1024));
    }
#if !ULSP_TEST_SANITIZED
    EXPECT_LE(resting.back(), resting.front() + growth_slack)
        << "the resting heap grew over " << cycles << " load-and-evict cycles";
    EXPECT_LE(resting.back(), anon_budget);
#endif
}

// A session left open on an idle project: the workspace's threads, watch and
// mappings go, and so does its heap — what it left in the interactive workers'
// heaps included, which stay because the session does.
TEST_F(DaemonIdleTest, AnOffloadedWorkspaceCostsNothingWhileItsSessionStays) {
    extra_env_["ULSP_WORKSPACE_IDLE_MS"] = "50";
    test::make_chain_repo(repo("a"), "alpha", 300);
    auto daemon_process = ulsp({"daemon", "run"}, home());
    ASSERT_TRUE(test::wait_until([&] { return fs::exists(socket()); }));
    const pid_t pid = daemon_process->pid();
    auto session = mcp(repo("a"));
    EXPECT_TRUE(test::settled(session.client->settle()));
    for (int i = 0; i < 300; i += 10) {
        (void)session.client->tool("explore", R"({"query":"alphaFn)" + std::to_string(i) + R"("})");
    }
    ASSERT_TRUE(test::wait_until([&] { return field(stats(), "workspaces_loaded") == "0"; }));
    EXPECT_EQ(field(stats(), "sessions"), "1");
    EXPECT_TRUE(test::wait_until([&] { return descriptors(pid, "inotify") == 0; }));
    EXPECT_TRUE(test::wait_until([&] { return mappings_under(pid, cache()) == 0; }));
#if !ULSP_TEST_SANITIZED
    const auto anon = [&] { return daemon::read_footprint(proc(pid))->anon_rss; };
    EXPECT_TRUE(test::wait_until([&] { return anon() <= anon_budget; }, 10s)) << anon();
    RecordProperty("offloaded_anon_kib", std::to_string(anon() / 1024));
#endif
    EXPECT_NE(session.client->tool("search", R"({"query":"alphaFn7"})").find("alphaFn7"),
              std::string::npos);
    session.process->close_input();
    EXPECT_EQ(session.process->wait(), 0);
}

/// A listening socket at `path`, as systemd's ulsp.socket would hold it.
int listen_at(const fs::path& path) {
    fs::create_directories(path.parent_path());
    fs::permissions(path.parent_path(), fs::perms::owner_all);
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    path.string().copy(static_cast<char*>(address.sun_path), sizeof(address.sun_path) - 1);
    EXPECT_EQ(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    EXPECT_EQ(::listen(fd, 16), 0);
    return fd;
}

/// A datagram socket at `path`, as systemd's $NOTIFY_SOCKET.
int notify_at(const fs::path& path) {
    const int fd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    path.string().copy(static_cast<char*>(address.sun_path), sizeof(address.sun_path) - 1);
    EXPECT_EQ(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    return fd;
}

std::vector<std::string> notifications(int fd) {
    std::vector<std::string> out;
    std::array<char, 256> buffer{};
    for (ssize_t n = 0; (n = ::recv(fd, buffer.data(), buffer.size(), MSG_DONTWAIT)) > 0;) {
        out.emplace_back(buffer.data(), static_cast<std::size_t>(n));
    }
    return out;
}

/// `ulsp daemon run` the way systemd starts it: the socket on fd 3,
/// LISTEN_PID naming the child itself, LISTEN_FDS=1.
pid_t start_activated(int listener, const std::map<std::string, std::string>& env) {
    std::vector<std::string> flat;
    for (const auto& [k, v] : env) {
        flat.push_back(k + "=" + v);
    }
    flat.emplace_back("LISTEN_FDS=1");
    std::string pid_var = "LISTEN_PID=" + std::string(24, '\0'); // filled in the child
    std::vector<char*> envp;
    for (auto& s : flat) {
        envp.push_back(s.data());
    }
    envp.push_back(pid_var.data());
    envp.push_back(nullptr);
    std::string exe = ULSP_BINARY;
    std::string daemon = "daemon";
    std::string run = "run";
    std::array<char*, 4> argv{exe.data(), daemon.data(), run.data(), nullptr};
    const pid_t child = ::fork();
    if (child == 0) {
        // Async-signal-safe only: dup2, fcntl, getpid, digits by hand, execve.
        ::dup2(listener, daemon::listen_fds_start);
        // dup2 clears close-on-exec, but not when the listener already is that descriptor,
        // as it is in a run by hand.
        ::fcntl(daemon::listen_fds_start, F_SETFD, 0);
        char* digits = pid_var.data() + std::strlen("LISTEN_PID=");
        char reversed[24];
        int n = 0;
        for (pid_t p = ::getpid(); p > 0; p /= 10) {
            reversed[n++] = static_cast<char>('0' + p % 10);
        }
        while (n > 0) {
            *digits++ = reversed[--n];
        }
        const int null = ::open("/dev/null", O_RDWR);
        ::dup2(null, 0);
        ::dup2(null, 1);
        ::execve(argv[0], argv.data(), envp.data());
        ::_exit(127);
    }
    return child;
}

/// Until a client waits at `listener`: when systemd starts the service.
bool client_waits(int listener) {
    pollfd waiting{.fd = listener, .events = POLLIN, .revents = 0};
    return ::poll(&waiting, 1, 60'000) == 1;
}

int exit_status(pid_t pid) {
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

TEST_F(DaemonIdleTest, SocketActivatedTheDaemonExitsWhenIdleAndTheSocketOutlivesIt) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    const int listener = listen_at(socket());
    ASSERT_GT(listener, 2);
    const fs::path notify_path = runtime_ / "notify";
    const int notify = notify_at(notify_path);
    auto env = this->env();
    env["ULSP_WORKSPACE_GRACE_MS"] = "50";
    env["ULSP_DAEMON_IDLE_EXIT_MS"] = "200";
    env["NOTIFY_SOCKET"] = notify_path.string();
    env["PATH"] = "/usr/bin:/bin";

    for (int start = 0; start < 2; ++start) { // the second start is systemd's restart
        // The client first, as under systemd: a daemon started before it is idle, and exits
        // in 200 ms, which a busy machine may need to start the client.
        auto session = mcp_started(repo("a")); // the shim connects; nothing is spawned
        ASSERT_TRUE(client_waits(listener));
        const pid_t pid = start_activated(listener, env);
        session.client->initialize();
        const std::string status = session.client->tool("status");
        EXPECT_EQ(field(status, "pid"), std::to_string(pid)) << "the activated daemon serves";
        session.process->close_input();
        EXPECT_EQ(session.process->wait(), 0);
        EXPECT_EQ(exit_status(pid), 0) << "idle: exits by itself, status 0 (no restart loop)";
        EXPECT_TRUE(fs::is_socket(socket())) << "the manager's socket is never unlinked";
        EXPECT_EQ(notifications(notify), (std::vector<std::string>{"READY=1", "STOPPING=1"}));
    }
    ::close(listener);
    ::close(notify);
    fs::remove(socket());
}

TEST_F(DaemonIdleTest, AnActivatedSocketBoundElsewhereIsRefusedAtStart) {
    const int listener = listen_at(runtime_ / "elsewhere" / "x.sock");
    auto env = this->env();
    env["PATH"] = "/usr/bin:/bin";
    const pid_t pid = start_activated(listener, env);
    EXPECT_EQ(exit_status(pid), 2) << "a ConfigError: the shim could never reach it";
    EXPECT_FALSE(fs::exists(socket()));
    ::close(listener);
}

} // namespace
