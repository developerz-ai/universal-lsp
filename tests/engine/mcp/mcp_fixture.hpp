// The MCP code tools end to end, in-process: the polyglot fixture copied to a
// scratch repo, indexed with `ulsp init` into a scratch cache, served by a
// real McpServer over the rpc harness. The watcher is a NullWatcher (the
// kernel is the outside); everything else runs for real.
#ifndef ULSP_TESTS_ENGINE_MCP_MCP_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_MCP_MCP_FIXTURE_HPP

#include "../cli/cli_fixture.hpp"
#include "../rpc/harness.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/watch/null_watcher.hpp"

#include <atomic>
#include <memory>
#include <optional>
#include <string>

namespace ulsp::test {

/// Events the test announces, delivered on the next poll: what a kernel
/// watcher would report after an out-of-editor write.
struct EventQueue {
    std::mutex mutex;
    std::vector<watch::WatchEvent> events;
};

class ScriptedWatcher final : public watch::Watcher {
public:
    explicit ScriptedWatcher(std::shared_ptr<EventQueue> queue) : queue_(std::move(queue)) {}

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<watch::WatchEvent>& out) override {
        const std::scoped_lock lock(queue_->mutex);
        out.insert(out.end(), queue_->events.begin(), queue_->events.end());
        queue_->events.clear();
    }

private:
    std::shared_ptr<EventQueue> queue_;
};

struct ToolCall {
    std::string text;
    bool is_error = false;
};

class McpFixture : public CliFixture {
protected:
    /// Indexes the repo (unless `index` is false) and starts a server over it.
    void start(bool index = true, std::chrono::milliseconds deadline = mcp::default_deadline) {
        if (index) {
            const auto r = run({"init", "--no-marker"});
            ASSERT_EQ(r.exit, cli::Exit::ok) << r.err;
        }
        mcp::CodeToolsOptions options;
        options.host.root = repo();
        options.host.cache_env = cache_env();
        options.host.threads = 2;
        options.deadline = deadline;
        options.host.watcher = [queue = events_](const fs::path&) {
            return std::make_unique<ScriptedWatcher>(queue);
        };
        server_.emplace(harness_.dispatcher, mcp::code_tools(harness_.clock, std::move(options)));
        harness_.send(R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{)"
                      R"("protocolVersion":"2025-06-18","capabilities":{}}})");
        harness_.send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
        harness_.out.wait_for(1);
        sent_ = 1;
    }

    ~McpFixture() override { server_.reset(); }

    McpFixture() = default;
    McpFixture(const McpFixture&) = delete;
    McpFixture& operator=(const McpFixture&) = delete;
    McpFixture(McpFixture&&) = delete;
    McpFixture& operator=(McpFixture&&) = delete;

    /// The raw response line to one request.
    std::string request(const std::string& method, const std::string& params_json) {
        const auto id = ++sent_;
        harness_.send(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":")" + method +
                      R"(","params":)" + params_json + "}");
        return harness_.out.wait_for(id)[id - 1];
    }

    ToolCall call(const std::string& tool, const std::string& arguments_json = "{}") {
        const auto response = request("tools/call", R"({"name":")" + tool + R"(","arguments":)" +
                                                        arguments_json + "}");
        const auto doc = rpc::JsonDoc::parse(response);
        const auto result = doc.root().field("result");
        EXPECT_TRUE(result.present()) << response;
        if (!result.present()) {
            return {response, true};
        }
        return {std::string(result.require("content").elements().at(0).require("text").as_string()),
                result.require("isError").as_bool()};
    }

    // Goldens: CliFixture::expect_golden, with ULSP_CLI_GOLDEN pointing at
    // tests/engine/mcp/fixtures for these suites (ULSP_UPDATE_GOLDEN=1 rewrites).

    /// Writes `text` to `path` (repo-relative) and announces it to the watcher.
    void write_file(const std::string& path, const std::string& text) {
        spit(repo() / path, text);
        const std::scoped_lock lock(events_->mutex);
        events_->events.push_back({watch::WatchEvent::Kind::path, path});
    }

    std::shared_ptr<EventQueue> events_ = std::make_shared<EventQueue>();
    Harness harness_{rpc::Protocol::mcp};
    std::optional<mcp::McpServer> server_;
    std::size_t sent_ = 0;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_MCP_MCP_FIXTURE_HPP
