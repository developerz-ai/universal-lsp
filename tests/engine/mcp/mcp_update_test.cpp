// What an MCP session does before its first question. A repository is loaded when it is asked
// about (ADR 0015); one that an update of ulsp left without an index is indexed from
// `initialized` on, so that nobody waits for it after each release. Through the front-end the
// daemon and the runner serve.
#include "../cli/cli_fixture.hpp"
#include "../daemon/repo_fixture.hpp"
#include "../rpc/harness.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/cache/overlay.hpp"
#include "engine/session/front_end.hpp"
#include "engine/watch/null_watcher.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::test::CliFixture;
using ulsp::test::Harness;
namespace fs = std::filesystem;
namespace session = ulsp::session;

class EngineMcpUpdate : public CliFixture {
protected:
    EngineMcpUpdate() {
        session::RegistryOptions options;
        options.host.registry = &ulsp::analysis::parse::LanguageRegistry::builtin();
        options.host.clock = &harness_.clock;
        options.host.cache_env = cache_env();
        options.host.threads = 2;
        options.host.watcher = [](const fs::path&) {
            return std::make_unique<ulsp::watch::NullWatcher>();
        };
        registry_.emplace(std::move(options));
    }

    void index_repository() { index(repo()); }

    void index(const fs::path& root) {
        ASSERT_EQ(run({"init", "--no-marker"}, {}, root).exit, ulsp::cli::Exit::ok);
    }

    /// An index of `root` that this version has only by another one's name.
    void leave_to_an_older_version(const fs::path& root) {
        const fs::path own = ulsp::cache::cache_dir_for(root, cache_env());
        const auto name = ulsp::cache::parse_cache_name(own.filename().string());
        fs::rename(own, own.parent_path() / (name.value().root + "-0.9.0-f12"));
    }

    /// Connects a client that says `initialized`, and then asks for no more than the tools.
    void connect(const fs::path& cwd) {
        front_end_ = session::make_front_end(harness_.dispatcher,
                                             {.registry = &*registry_,
                                              .process = &process_,
                                              .cwd = cwd,
                                              .answer_deadline = std::chrono::minutes{1}});
        harness_.send(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{)"
                      R"("protocolVersion":"2025-06-18","capabilities":{}}})");
        harness_.send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
        harness_.send(R"({"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}})");
        // It is answered after what `initialized` starts.
        EXPECT_NE(harness_.out.message(2).find("explore"), std::string::npos);
    }

    Harness harness_{ulsp::rpc::Protocol::mcp};
    session::ProcessInfo process_{"runner", 0, harness_.clock.now(), &harness_.clock};
    std::optional<session::WorkspaceRegistry> registry_;
    std::unique_ptr<ulsp::runner::FrontEnd> front_end_; // drained first
};

TEST_F(EngineMcpUpdate, ARepositoryThatAnUpdateLeftWithoutAnIndexIsIndexedUnasked) {
    index_repository();
    leave_to_an_older_version(repo());
    connect(repo());
    const auto hosts = registry_->hosts();
    ASSERT_EQ(hosts.size(), 1U);
    EXPECT_TRUE(ulsp::test::wait_until([&] { return hosts.front()->status().complete; }));
}

TEST_F(EngineMcpUpdate, NoOtherRepositoryIsLoadedBeforeItIsAskedAbout) {
    connect(repo());
    EXPECT_TRUE(registry_->hosts().empty()) << "nobody ever had it indexed";
    front_end_.reset();
}

// An agent opened in `~`: a version before this one indexed it, and nobody asked for that.
TEST_F(EngineMcpUpdate, AHomeDirectoryIsLoadedForNoOlderIndex) {
    ulsp::test::spit(home() / "a.py", "def alpha():\n    pass\n");
    ulsp::test::spit(home() / "ulsp.toml", ""); // makes it a project for one `init`
    index(home());
    fs::remove(home() / "ulsp.toml");
    leave_to_an_older_version(home());
    EXPECT_EQ(ulsp::cache::index_before_update(fs::canonical(home()), cache_env()), std::nullopt);
    connect(home());
    EXPECT_TRUE(registry_->hosts().empty());
    harness_.send(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"search",)"
                  R"("arguments":{"query":"alpha"}}})");
    EXPECT_NE(harness_.out.message(3).find("is your home directory, not a project"),
              std::string::npos)
        << harness_.out.message(3);
}

TEST_F(EngineMcpUpdate, AnIndexOfThisVersionIsReadWhenItIsNeeded) {
    index_repository();
    connect(repo());
    EXPECT_TRUE(registry_->hosts().empty());
}

} // namespace
