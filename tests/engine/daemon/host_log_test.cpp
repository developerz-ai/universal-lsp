// What a workspace says in the daemon's log to somebody who runs it: that its index is whole, how
// large it is and how long that took, once and not at every save.
#include "../core/temp_dir.hpp"
#include "../workspace/rescan_watcher.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/log.hpp"
#include "engine/session/workspace_registry.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto deadline = 60s;

class HostLogTest : public testing::Test {
protected:
    HostLogTest() { test::make_chain_repo(repo(), "alpha", 40); }

    fs::path repo() const { return scratch_.path() / "a"; }

    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.log = &log_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [this](const fs::path&) {
            return std::make_unique<test::RescanWatcher>(looks_);
        };
        o.host.threads = 2;
        o.host.tick = 5ms;
        o.host.integrate_all_below = 8;
        // The first file that is read takes 2.5 s, by the clock of the test.
        o.host.extract_fault = [this](const std::string&) {
            if (!slow_.exchange(true)) {
                clock_.advance(2500ms);
            }
        };
        return o;
    }

    /// The lines of the log with `text` in them.
    std::vector<std::string> lines_with(const std::string& text) const {
        std::vector<std::string> out;
        std::ifstream file(scratch_.path() / "log");
        for (std::string line; std::getline(file, line);) {
            if (line.find(text) != std::string::npos) {
                out.push_back(line);
            }
        }
        return out;
    }

    test::TempDir scratch_;
    core::FakeClock clock_;
    core::Logger log_{{.file = scratch_.path() / "log"}, clock_};
    std::atomic<bool> slow_ = false;
    std::atomic<std::uint64_t> looks_ = 0; // raised after a write
};

TEST_F(HostLogTest, SaysHowLongAnIndexTookAndHowLargeItIs) {
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    const auto whole = lines_with("the index is whole");
    ASSERT_EQ(whole.size(), 1U);
    EXPECT_NE(whole[0].find("after 2500 ms: 41 files, 40 symbols; 41 files were read for it"),
              std::string::npos)
        << whole[0];
}

// `status` had "complete: true, files_pending: 0" for a repository that was deleted.
TEST_F(HostLogTest, ItsStatusSaysThatTheDirectoryIsNotThere) {
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    EXPECT_EQ(lease.host().status().problem, "");
    fs::rename(repo(), scratch_.path() / "b");
    EXPECT_EQ(lease.host().status().problem, "the directory is not there: it was deleted or moved "
                                             "(fix: pass where it is now as projectPath)");
    fs::rename(scratch_.path() / "b", repo());
    EXPECT_EQ(lease.host().status().problem, "");
}

#if !defined(_WIN32)
// The container runs as any user, and a project may be its owner's alone: "there is no file here".
// A question about it is an error, for an index without a file would answer it.
TEST_F(HostLogTest, ItsStatusSaysThatTheDirectoryMayNotBeRead) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root may read all of it";
    }
    session::WorkspaceRegistry registry(options());
    fs::permissions(repo(), fs::perms::none);
    {
        const session::Lease lease = registry.acquire(repo());
        EXPECT_THROW(static_cast<void>(lease.host().settle({}, deadline)), core::IoError);
        EXPECT_EQ(lease.host().status().problem,
                  "this user may not read the directory, so nothing in it is found "
                  "(fix: run ulsp, or its container, as a user who may)");
    }
    fs::permissions(repo(), fs::perms::owner_all);
    const session::Lease lease = registry.acquire(repo());
    EXPECT_FALSE(lease.host().settle({}, deadline).timed_out) << "each question tries again";
    EXPECT_EQ(lease.host().status().problem, "");
}

// Asked about what is in such a directory, the system says no more than that: not that it is gone.
TEST_F(HostLogTest, ItsStatusTellsADirectoryBehindAShutOneFromOneThatIsGone) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root may read all of it";
    }
    const fs::path parent = scratch_.path() / "shut";
    test::make_chain_repo(parent / "a", "alpha", 2);
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(parent / "a");
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    fs::permissions(parent, fs::perms::none);
    const std::string problem = lease.host().status().problem;
    fs::permissions(parent, fs::perms::owner_all);
    EXPECT_TRUE(problem.starts_with("this user may not read the directory")) << problem;
    EXPECT_EQ(lease.host().status().problem, "");
}
#endif

TEST_F(HostLogTest, SaysThatItCaughtUpWithMuchAndNothingOfASave) {
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);

    test::write_file(repo() / "src/one.ts", "export const one = 1;\n");
    ++looks_;
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    EXPECT_TRUE(lines_with("caught up").empty()) << "each save of an agent would be a line";

    for (int i = 0; i < 20; ++i) { // a branch is switched
        test::write_file(repo() / ("src/new/n" + std::to_string(i) + ".ts"),
                         "export const n" + std::to_string(i) + " = 1;\n");
    }
    slow_ = false;
    ++looks_;
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    const auto caught_up = lines_with("caught up");
    ASSERT_EQ(caught_up.size(), 1U);
    EXPECT_NE(caught_up[0].find("caught up with 20 changed files in 2500 ms: 62 files"),
              std::string::npos)
        << caught_up[0];
    EXPECT_EQ(lines_with("the index is whole").size(), 1U);
}

} // namespace
