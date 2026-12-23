// A worktree a host serves before anything indexed it: it starts from another checkout's
// index, and what it answers in the meantime is about its own files. The backlog here is
// longer than a request integrates whole, so it is demand that decides what goes first.
#include "../core/hold.hpp"
#include "../core/temp_dir.hpp"
#include "../workspace/git_repository.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/null_watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto deadline = 60s;
/// Long enough for a host that is not held; a held one always overruns it.
constexpr auto soon = 300ms;

class WorktreeBaseTest : public testing::Test {
protected:
    fs::path at(const std::string& name) const { return scratch_.path() / name; }

    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [](const fs::path&) { return std::make_unique<watch::NullWatcher>(); };
        o.host.threads = 2;
        o.host.tick = 1h; // no indexing nobody asked for
        o.host.integrate_all_below = 8;
        return o;
    }

    static bool finds(const indexer::IndexSnapshot& snap, const std::string& name) {
        return !indexer::resolve_symbol(snap, name).empty();
    }

    /// Worktrees `one`, indexed, and `two`, not: `alpha` is in both, `beta` in `one`
    /// alone and `gamma` in `two` alone.
    void make_checkouts() {
        const test::GitRepository bare(at("project.git"));
        test::make_chain_repo(at("one"), "alpha", 30);
        test::make_chain_repo(at("one") / "extra", "beta", 30);
        bare.worktree(at("one"), std::string(40, 'a'));
        test::make_chain_repo(at("two"), "alpha", 30);
        test::make_chain_repo(at("two") / "more", "gamma", 30);
        bare.worktree(at("two"), std::string(40, 'b'));
        session::WorkspaceRegistry registry(options());
        const session::Lease one = registry.acquire(at("one"));
        ASSERT_FALSE(one.host().settle({}, deadline).timed_out);
    }

    void expect_only_files_of_two(const indexer::IndexSnapshot& snap) const {
        EXPECT_TRUE(finds(snap, "alphaFn20")) << "from the other checkout's index";
        EXPECT_FALSE(finds(snap, "betaFn20"));
        for (const auto& record : snap.files()) {
            EXPECT_TRUE(fs::exists(at("two") / record->path)) << record->path;
        }
    }

    core::FakeClock clock_;
    test::TempDir scratch_;
};

TEST_F(WorktreeBaseTest, AnAnswerNamesNoFileOnlyTheOtherCheckoutHas) {
    ASSERT_NO_FATAL_FAILURE(make_checkouts());
    session::WorkspaceRegistry registry(options());
    const session::Lease two = registry.acquire(at("two"));
    const auto answer = two.host().prepare({{}, "gammaFn20"}, {}, deadline);
    ASSERT_TRUE(answer.snapshot);
    EXPECT_TRUE(finds(*answer.snapshot, "gammaFn20")) << "asked for, so read first";
    expect_only_files_of_two(*answer.snapshot);
}

TEST_F(WorktreeBaseTest, NorDoesOneTheDeadlineCutShort) {
    ASSERT_NO_FATAL_FAILURE(make_checkouts());
    test::Hold extracting;
    auto held = options();
    held.host.extract_fault = [&](const std::string&) { extracting.pass(); };
    session::WorkspaceRegistry registry(held);
    const session::Lease two = registry.acquire(at("two"));
    extracting.close();
    const auto ask = [&] { return two.host().prepare({{}, "gammaFn20"}, {}, soon); };
    auto cut = ask();
    EXPECT_TRUE(extracting.holds());
    if (!cut.snapshot) {
        cut = ask(); // a busy machine: its time was up before the index was loaded
    }
    extracting.open();
    ASSERT_TRUE(cut.timed_out);
    ASSERT_TRUE(cut.snapshot);
    EXPECT_FALSE(finds(*cut.snapshot, "gammaFn20"));
    expect_only_files_of_two(*cut.snapshot);
}

} // namespace
