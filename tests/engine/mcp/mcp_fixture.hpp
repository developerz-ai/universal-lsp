// The MCP code tools end to end, in-process: the polyglot fixture copied to a
// scratch repo, indexed with `ulsp init` into a scratch cache, served by a
// real McpServer over the rpc harness from a real session and workspace
// registry (what the daemon and runner mode serve). The watcher is scripted
// (the kernel is the outside); everything else runs for real.
#ifndef ULSP_TESTS_ENGINE_MCP_MCP_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_MCP_MCP_FIXTURE_HPP

#include "../cli/cli_fixture.hpp"
#include "../core/hold.hpp"
#include "../rpc/harness.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/text_frame.hpp"
#include "engine/watch/null_watcher.hpp"

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {

/// Events the test announces, delivered on the next poll of the checkout they are of:
/// what a kernel watcher would report after an out-of-editor write.
class EventQueue {
public:
    void add(const fs::path& root, const std::string& path,
             watch::WatchEvent::Kind kind = watch::WatchEvent::Kind::path) {
        const std::scoped_lock lock(mutex_);
        events_[fs::canonical(root)].push_back({kind, path});
    }

    void take(const fs::path& root, std::vector<watch::WatchEvent>& out) {
        const std::scoped_lock lock(mutex_);
        auto& events = events_[root];
        out.insert(out.end(), events.begin(), events.end());
        events.clear();
    }

private:
    std::mutex mutex_;
    std::map<fs::path, std::vector<watch::WatchEvent>> events_;
};

class ScriptedWatcher final : public watch::Watcher {
public:
    ScriptedWatcher(std::shared_ptr<EventQueue> queue, const fs::path& root)
        : queue_(std::move(queue)), root_(fs::canonical(root)) {}

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<watch::WatchEvent>& out) override {
        queue_->take(root_, out);
    }

private:
    std::shared_ptr<EventQueue> queue_;
    fs::path root_;
};

/// A `next:` line taken apart: the tool, and its arguments as JSON.
struct NextCall {
    std::string tool;
    std::string arguments;
};

struct ToolCall {
    std::string text;
    bool is_error = false;

    /// What the answer offers next, as an agent would send it. Fails the test for a line
    /// that is no call: an agent that follows it gets an error.
    std::vector<NextCall> next() const {
        constexpr std::string_view prefix = "next: ";
        std::vector<NextCall> out;
        for (std::size_t at = 0; at < text.size();) {
            const auto line = std::string_view(text).substr(at, text.find('\n', at) - at);
            at += line.size() + 1;
            if (!line.starts_with(prefix)) {
                continue;
            }
            const auto call = line.substr(prefix.size());
            const auto space = std::min(call.find(' '), call.size());
            try {
                const auto arguments = rpc::JsonDoc::parse(call.substr(space));
                EXPECT_TRUE(arguments.root().is_object()) << line;
            } catch (const core::Error& e) {
                ADD_FAILURE() << line << " is no call: " << e.what();
            }
            out.push_back({std::string(call.substr(0, space)), std::string(call.substr(space))});
        }
        return out;
    }
};

class McpFixture : public CliFixture {
protected:
    /// The time a call has here. Longer than the 8 s that a client gets: an answer cut short is for
    /// the tests that ask for one, not for a sanitizer's build on a busy machine.
    static constexpr std::chrono::milliseconds call_deadline = std::chrono::minutes{1};

    /// Indexes the repo and loads it into the session's workspace, as an
    /// earlier call would have (unless `index` is false: a cold repository the
    /// first call indexes on demand), then starts a server over the session.
    /// Loaded first so a test's own out-of-editor write lands after the load.
    void start(bool index = true, std::chrono::milliseconds deadline = call_deadline) {
        if (index) {
            const auto r = run({"init", "--no-marker"});
            ASSERT_EQ(r.exit, cli::Exit::ok) << r.err;
        }
        // No earlier than the index was made: from a table of later than now nothing is proven.
        harness_.clock.advance(clock_.wall_now() - harness_.clock.wall_now());
        session::RegistryOptions options;
        options.host.registry = &analysis::parse::LanguageRegistry::builtin();
        options.host.clock = &harness_.clock;
        options.host.cache_env = cache_env();
        options.host.threads = 2;
        options.host.extract_fault = [this](const std::string&) {
            if (on_extract_) {
                on_extract_();
            }
            extracting_.pass();
        };
        options.host.watcher = [queue = events_](const fs::path& root) {
            return std::make_unique<ScriptedWatcher>(queue, root);
        };
        if (tune_host_) {
            tune_host_(options.host);
        }
        registry_.emplace(std::move(options));
        session_.emplace(*registry_, cwd_.empty() ? repo() : cwd_, process_);
        if (index) {
            warm();
        }
        server_.emplace(harness_.dispatcher,
                        mcp::code_tools(*session_, tool_clock_ ? *tool_clock_ : harness_.clock,
                                        mcp::CodeToolsOptions{deadline, resumed_}));
        harness_.send(R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{)"
                      R"("protocolVersion":"2025-06-18","capabilities":{}}})");
        harness_.send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
        harness_.out.wait_for(1);
        sent_ = 1;
    }

    ~McpFixture() override {
        extracting_.open();
        server_.reset();
        session_.reset();
        registry_.reset();
    }

    /// Loads the session's workspace and integrates everything on disk.
    void warm() {
        const auto settled = session_->workspace("").settle({}, std::chrono::minutes{1});
        ASSERT_FALSE(settled.timed_out);
    }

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
        return harness_.out.message(id);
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
        ToolCall answer{
            std::string(result.require("content").elements().at(0).require("text").as_string()),
            result.require("isError").as_bool()};
        static_cast<void>(answer.next()); // every line of every answer a test asks for
        return answer;
    }

    /// `{<members>,"projectPath":"<root>"}`.
    static std::string in_project(const fs::path& root, const std::string& members) {
        return "{" + members + (members.empty() ? "" : ",") + R"("projectPath":)" +
               render::quote(core::path_to_utf8(root)) + "}";
    }

    // Goldens: CliFixture::expect_golden, with ULSP_CLI_GOLDEN pointing at
    // tests/engine/mcp/fixtures for these suites (ULSP_UPDATE_GOLDEN=1 rewrites).

    /// Writes `text` to `path` (repo-relative) and announces it to the watcher: the
    /// directory, when it is new.
    void write_file(const std::string& path, const std::string& text) {
        for (auto slash = path.find('/'); slash != std::string::npos;
             slash = path.find('/', slash + 1)) {
            if (!fs::exists(repo() / path.substr(0, slash))) {
                spit(repo() / path, text);
                events_->add(repo(), path.substr(0, slash + 1), watch::WatchEvent::Kind::subtree);
                return;
            }
        }
        spit(repo() / path, text);
        events_->add(repo(), path);
    }

    /// Where the client started; empty: in the repository's root. Set before `start`.
    fs::path cwd_;
    /// What a test hosts its workspaces with instead. Set before `start`.
    std::function<void(session::HostOptions&)> tune_host_;
    /// What the tools read their deadline from instead of the harness's clock. Set before `start`.
    const core::Clock* tool_clock_ = nullptr;
    /// The session began at another daemon. Set before `start`.
    bool resumed_ = false;
    /// Called for each file that is parsed, on the thread that does. Set before the call.
    std::function<void()> on_extract_;
    /// Closed, no file gets parsed.
    Hold extracting_;
    std::shared_ptr<EventQueue> events_ = std::make_shared<EventQueue>();
    Harness harness_{rpc::Protocol::mcp};
    session::ProcessInfo process_{"runner", 0, harness_.clock.now(), &harness_.clock};
    std::optional<session::WorkspaceRegistry> registry_;
    std::optional<session::Session> session_;
    std::optional<mcp::McpServer> server_;
    std::size_t sent_ = 0;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_MCP_MCP_FIXTURE_HPP
