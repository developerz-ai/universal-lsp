// What an MCP session does before its first question. A repository is loaded when it is asked
// about (ADR 0015); one that an update of ulsp left without an index is indexed from
// `initialized` on, so that nobody waits for it after each release. Through the front-end the
// daemon and the runner serve.
#include "../cli/cli_fixture.hpp"
#include "../daemon/repo_fixture.hpp"
#include "../rpc/harness.hpp"
#include "analysis/parse/language_registry.hpp"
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

    void index_repository() { ASSERT_EQ(run({"init", "--no-marker"}).exit, ulsp::cli::Exit::ok); }

    /// Connects a client that says `initialized`, and then asks for no more than the tools.
    void connect() {
        front_end_ = session::make_front_end(harness_.dispatcher,
                                             {.registry = &*registry_,
                                              .process = &process_,
                                              .cwd = repo(),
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
    const auto name = ulsp::cache::parse_cache_name(cache_dir().filename().string());
    fs::rename(cache_dir(), cache_dir().parent_path() / (name.value().root + "-0.9.0-f12"));
    connect();
    const auto hosts = registry_->hosts();
    ASSERT_EQ(hosts.size(), 1U);
    EXPECT_TRUE(ulsp::test::wait_until([&] { return hosts.front()->status().complete; }));
}

TEST_F(EngineMcpUpdate, NoOtherRepositoryIsLoadedBeforeItIsAskedAbout) {
    connect();
    EXPECT_TRUE(registry_->hosts().empty()) << "nobody ever had it indexed";
    front_end_.reset();
}

TEST_F(EngineMcpUpdate, AnIndexOfThisVersionIsReadWhenItIsNeeded) {
    index_repository();
    connect();
    EXPECT_TRUE(registry_->hosts().empty());
}

} // namespace
