// A repository that is deleted and made again at the same path while a session is open: `git
// worktree remove` and `add`. Somebody stands in the directory all the while, as `ulsp serve --mcp`
// does and the shell beside it, so the kernel says nothing of it. Linux: elsewhere the watch goes
// by the path, or fails with its directory.
#include "../core/temp_dir.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/handles.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/watcher.hpp"
#include "repo_fixture.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto deadline = 60s;

class RootReturnsTest : public testing::Test {
protected:
    RootReturnsTest() {
        test::make_chain_repo(root(), "alpha", 20);
        stands_ = core::UniqueFd(::open(root().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        options_.host.registry = &analysis::parse::LanguageRegistry::builtin();
        options_.host.clock = &clock_;
        options_.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        options_.host.threads = 2;
        options_.host.tick = 5ms;
        options_.host.watcher = [](const fs::path& opened) {
            return watch::make_native_watcher(opened);
        };
        options_.host.extract_fault = [this](const std::string&) {
            if (delete_now_.exchange(false)) {
                fs::remove_all(root());
            }
        };
    }

    fs::path root() const { return scratch_.path() / "repo"; }

    static bool finds(const session::Lease& lease, const std::string& name) {
        const auto answer = lease.host().settle({}, deadline);
        EXPECT_FALSE(answer.timed_out);
        return answer.snapshot && !indexer::resolve_symbol(*answer.snapshot, name).empty();
    }

    /// Another tree is put there, and changed once more.
    void comes_back(const session::Lease& lease) const {
        EXPECT_FALSE(finds(lease, "alphaFn3"));
        test::write_file(root() / "src/back.ts", "export function backAgain(): void {}\n");
        EXPECT_TRUE(finds(lease, "backAgain"));
        test::write_file(root() / "src/later.ts", "export function laterOn(): void {}\n");
        EXPECT_TRUE(finds(lease, "laterOn"));
    }

    core::FakeClock clock_;
    test::TempDir scratch_;
    core::UniqueFd stands_;
    session::RegistryOptions options_;
    std::atomic<bool> delete_now_ = false;
};

TEST_F(RootReturnsTest, AfterItWasIndexed) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_TRUE(finds(lease, "alphaFn3"));
    fs::remove_all(root());
    comes_back(lease);
}

TEST_F(RootReturnsTest, WhileItIsIndexedForTheFirstTime) {
    delete_now_ = true;
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    static_cast<void>(finds(lease, "alphaFn3")); // some files are read before they go
    comes_back(lease);
    EXPECT_FALSE(delete_now_) << "it was deleted while files were read";
}

} // namespace
