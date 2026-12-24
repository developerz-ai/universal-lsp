// A degraded watcher is loud: one warning in the log when it happens, and
// `status` (the text the MCP tool, the LSP extension and the CLI all print)
// says so with the reason and the fix. Skipped files are counted and named
// there too. The host is real; the kernel's change feed is scripted.
#include "../core/temp_dir.hpp"
#include "../daemon/repo_fixture.hpp"
#include "engine/core/log.hpp"
#include "engine/session/session.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/watcher.hpp"
#include "git_index_writer.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto deadline = 60s;

/// Reports one lost-events overflow each time the test asks for one. The host
/// thread polls; the test thread only flips the flag.
class ScriptedWatcher final : public watch::Watcher {
public:
    explicit ScriptedWatcher(std::atomic<bool>& overflow) : overflow_(overflow) {}

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<watch::WatchEvent>& out) override {
        if (overflow_.exchange(false)) {
            out.push_back({watch::WatchEvent::Kind::overflow, {}});
        }
    }

private:
    std::atomic<bool>& overflow_;
};

class WatchHealthTest : public testing::Test {
protected:
    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.log = &log_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [this](const fs::path&) {
            return std::make_unique<ScriptedWatcher>(overflow_);
        };
        o.host.threads = 2;
        o.host.tick = 5ms;
        return o;
    }

    std::string status(const session::WorkspaceRegistry& registry) const {
        const session::ProcessInfo process{"daemon", 1, clock_.now(), &clock_};
        return session::render_status(registry, process);
    }

    std::size_t warnings() const {
        std::ifstream in(log_file());
        std::size_t count = 0;
        for (std::string line; std::getline(in, line);) {
            if (line.find("file watching is degraded") != std::string::npos) {
                ++count;
            }
        }
        return count;
    }

    std::string log_text() const {
        std::ifstream in(log_file());
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    fs::path log_file() const { return scratch_.path() / "ulsp.log"; }

    fs::path repo() const { return scratch_.path() / "repo"; }

    test::TempDir scratch_;
    core::FakeClock clock_;
    core::Logger log_{core::LogConfig{scratch_.path() / "ulsp.log"}, clock_};
    std::atomic<bool> overflow_{false};
};

TEST_F(WatchHealthTest, AHealthyWatchSaysOkAndCountsNothingSkipped) {
    test::make_chain_repo(repo(), "alpha", 3);
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);

    const std::string text = status(registry);
    EXPECT_NE(text.find("  watch: injected, ok\n"), std::string::npos) << text;
    EXPECT_EQ(text.find("watch_problem"), std::string::npos) << text;
    EXPECT_NE(text.find("  skipped: 0 files (0 over the size limit, 0 binary), 0 symlinks, "
                        "0 unreadable\n"),
              std::string::npos)
        << text;
    EXPECT_EQ(text.find("skipped_files"), std::string::npos) << text;
    EXPECT_EQ(warnings(), 0U);
}

// Sizes and times with their unit: nobody reads 2147483648.
TEST_F(WatchHealthTest, ThePageIsForAPersonToRead) {
    test::make_chain_repo(repo(), "alpha", 3);
    auto o = options();
    o.memory_budget = std::uint64_t{2} << 30;
    session::WorkspaceRegistry registry(o);
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);

    const session::ProcessInfo process{"daemon", 7, clock_.now() - 2h - 14min, &clock_};
    const std::string text = session::render_status(registry, process);
    for (const std::string line :
         {"(daemon, pid 7), up 2h 14m, 1 workspace, 1 session\n", "\nuptime: 2h 14m\n",
          "\nmemory_budget: 2.0 GiB\n", "\n  last_used: 0s ago\n", "\n  files_done: 4\n",
          "\n    config: 1 file, 0 symbols, ", "\n    typescript: 3 files, 3 symbols, "}) {
        EXPECT_NE(text.find(line), std::string::npos) << line << " in\n" << text;
    }
    EXPECT_TRUE(std::regex_search(text, std::regex("\n  memory: [0-9.]+ [KM]iB\n"))) << text;
}

TEST_F(WatchHealthTest, LostEventsAreLoggedOnceAndShownWithTheReasonAndTheFix) {
    test::make_chain_repo(repo(), "alpha", 3);
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    auto& host = lease.host();
    ASSERT_FALSE(host.settle({}, deadline).timed_out);
    ASSERT_FALSE(host.status().watch.degraded);

    overflow_ = true;
    // The host thread polled the overflow in its tick or in this settle: both
    // publish before the settle returns.
    ASSERT_FALSE(host.settle({}, deadline).timed_out);
    ASSERT_TRUE(host.status().watch.degraded);

    const std::string text = status(registry);
    EXPECT_NE(text.find("  watch: injected, degraded\n"), std::string::npos) << text;
    const std::string advice(workspace::Workspace::lost_events_advice());
    EXPECT_NE(text.find("  watch_problem: watcher lost events (queue overflow); rescanned the "
                        "workspace. If it recurs: " +
                        advice + "\n"),
              std::string::npos)
        << text;
    EXPECT_EQ(warnings(), 1U) << log_text();
    EXPECT_NE(log_text().find("\"level\":\"warn\""), std::string::npos) << log_text();
    EXPECT_NE(log_text().find(advice), std::string::npos) << log_text();
    EXPECT_NE(advice.find("exclude directories in ulsp.toml"), std::string::npos);
#if defined(__linux__)
    EXPECT_NE(advice.find("fs.inotify.max_queued_events"), std::string::npos);
#else
    EXPECT_EQ(advice.find("inotify"), std::string::npos) << "a Linux sysctl fixes no other backend";
#endif

    // Degraded is sticky; a second overflow with the same reason is not a second warning.
    overflow_ = true;
    ASSERT_FALSE(host.settle({}, deadline).timed_out);
    ASSERT_FALSE(host.settle({}, deadline).timed_out);
    EXPECT_EQ(warnings(), 1U) << log_text();
}

TEST_F(WatchHealthTest, SkippedFilesAreCountedAndNamedWithTheirReason) {
    test::make_chain_repo(repo(), "alpha", 3);
    test::write_file(repo() / "assets" / "logo.png", std::string("\x89PNG\0\0\0\0", 8));
    test::write_file(repo() / "dump.sql", std::string((std::size_t{4} << 20) + 1, 'x'));
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);

    const std::string text = status(registry);
    EXPECT_NE(text.find("  skipped: 2 files (1 over the size limit, 1 binary), 0 symlinks, "
                        "0 unreadable\n"
                        "  skipped_files:\n"
                        "    assets/logo.png: binary (a NUL byte in its first 8000 bytes)\n"
                        "    dump.sql: 4.1 MiB is over the 4.0 MiB index limit\n"),
              std::string::npos)
        << text;
    EXPECT_EQ(lease.host().status().files_done, 4U) << "three modules and package.json";
}

TEST_F(WatchHealthTest, WhatIsLeftOutByNameIsNamedWithItsFilesAndTheLineThatBringsItBack) {
    test::make_chain_repo(repo(), "alpha", 3);
    test::write_file(repo() / "node_modules" / "lib.ts", "export const x = 1;\n");
    test::write_file(repo() / "node_modules" / "LICENSE", "MIT\n");
    test::write_git_index(repo(), {"node_modules/LICENSE", "node_modules/lib.ts"});
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);

    const std::string text = status(registry);
    EXPECT_NE(text.find(" · 1 tracked source files left out, see status\n"), std::string::npos)
        << text;
    EXPECT_NE(
        text.find(
            "  left_out: (`[index]` lines for ulsp.toml bring one back)\n"
            "    node_modules/ (2 tracked files, 1 source): exclude = [\"!/node_modules/\"]\n"),
        std::string::npos)
        << text;

    // `git add` of a directory left out is news although no indexed file changed.
    test::write_file(repo() / "Pods" / "y.ts", "export const y = 1;\n");
    test::write_git_index(repo(), {"Pods/y.ts", "node_modules/LICENSE", "node_modules/lib.ts"});
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    EXPECT_NE(status(registry).find("    Pods/ (1 tracked file, 1 source): "), std::string::npos)
        << status(registry);
}

} // namespace
