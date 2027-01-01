// The LSP front-end end to end, in-process: a real LspServer with the index
// backend over a scratch copy of the polyglot fixture and a scratch cache,
// its folders leased from a real session and workspace registry (what the
// daemon and runner mode serve), driven through the dispatcher exactly as the
// transport would. The watcher is a RescanWatcher (the kernel is the outside):
// what a test writes is in the index once `settle_index` returns, and before
// that only if a load finds it. The diagnostics debounce runs on a FakeClock
// the test advances. Waits are on condition variables over the messages the
// session sends — never on sleep.
#ifndef ULSP_TESTS_ENGINE_LSP_LSP_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_LSP_LSP_FIXTURE_HPP

#include "../index/index_fixture.hpp"
#include "../rpc/harness.hpp"
#include "../workspace/rescan_watcher.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/lsp/index_backend.hpp"
#include "engine/lsp/server.hpp"
#include "engine/lsp/uri.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {

/// Every message the session sent, parsed, with a wait on a predicate.
class MessageLog {
public:
    rpc::Sink sink() {
        return [this](std::string body) {
            if (on_send_) {
                on_send_();
            }
            {
                const std::scoped_lock lock(mutex_);
                messages_.push_back(std::move(body));
            }
            arrived_.notify_all();
        };
    }

    /// The first message (from `from` on) `match` accepts; fails the test
    /// after `wait_limit`.
    std::string wait(const std::function<bool(const rpc::JsonValue&)>& match,
                     const std::string& what, std::size_t from = 0) {
        std::unique_lock lock(mutex_);
        std::optional<std::string> found;
        const bool ok = arrived_.wait_for(lock, wait_limit, [&] {
            found = find(match, from);
            return found.has_value();
        });
        EXPECT_TRUE(ok) << "no message: " << what;
        return found.value_or("");
    }

    /// Whether such a message was sent already.
    bool has(const std::function<bool(const rpc::JsonValue&)>& match) {
        const std::scoped_lock lock(mutex_);
        return find(match, 0).has_value();
    }

    /// How many such messages were sent already.
    std::size_t count(const std::function<bool(const rpc::JsonValue&)>& match) {
        const std::scoped_lock lock(mutex_);
        return static_cast<std::size_t>(
            std::ranges::count_if(messages_, [&](const std::string& body) {
                return match(rpc::JsonDoc::parse(body).root());
            }));
    }

    std::size_t size() {
        const std::scoped_lock lock(mutex_);
        return messages_.size();
    }

    /// Runs before each message is logged, on the thread that sends it.
    std::function<void()> on_send_;

private:
    std::optional<std::string> find(const std::function<bool(const rpc::JsonValue&)>& match,
                                    std::size_t from) const {
        for (std::size_t i = from; i < messages_.size(); ++i) {
            const auto doc = rpc::JsonDoc::parse(messages_[i]);
            if (match(doc.root())) {
                return messages_[i];
            }
        }
        return std::nullopt;
    }

    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<std::string> messages_;
};

/// A response: the parsed message and its result (or error).
struct Reply {
    std::shared_ptr<rpc::JsonDoc> doc;

    rpc::JsonValue result() const { return doc->root().field("result"); }

    std::int64_t error() const {
        const auto e = doc->root().field("error");
        return e.present() ? e.require("code").as_int() : 0;
    }

    std::string message() const {
        const auto e = doc->root().field("error");
        return e.present() ? std::string(e.require("message").as_string()) : "";
    }
};

class LspFixture : public testing::Test {
protected:
    LspFixture() { copy_tree(ULSP_POLYGLOT_FIXTURE, repo()); }

    ~LspFixture() override {
        server_.reset();
        session_.reset();
        registry_.reset();
    }

    LspFixture(const LspFixture&) = delete;
    LspFixture& operator=(const LspFixture&) = delete;
    LspFixture(LspFixture&&) = delete;
    LspFixture& operator=(LspFixture&&) = delete;

    fs::path repo() const { return scratch_.path() / "repo"; }

    cache::CacheEnv cache_env() const {
        return {(scratch_.path() / "xdg").string(), (scratch_.path() / "home").string(),
                std::nullopt};
    }

    std::string uri(const std::string& relative, const fs::path& root = {}) const {
        return lsp::path_to_uri(fs::canonical(root.empty() ? repo() : root) / relative);
    }

    lsp::IndexBackendOptions backend_options() {
        session::RegistryOptions registry;
        registry.host.registry = &analysis::parse::LanguageRegistry::builtin();
        registry.host.clock = host_clock_;
        registry.host.cache_env = cache_env();
        registry.host.threads = index_threads_;
        registry.host.extract_fault = extract_fault_;
        registry.host.integrate_all_below = integrate_all_below_;
        registry.host.watcher = [this](const fs::path&) {
            if (on_load_) {
                on_load_();
            }
            return std::make_unique<RescanWatcher>(looks_);
        };
        registry_.emplace(std::move(registry));
        session_.emplace(*registry_, repo(), process_);
        lsp::IndexBackendOptions options;
        options.clock = &clock_;
        options.workspaces = &*session_;
        options.on_request = on_request_;
        return options;
    }

    /// The server alone, before any message.
    void start_server() {
        server_.emplace(dispatcher_, std::vector<lsp::LanguageTier>{},
                        lsp::make_index_backend(backend_options()));
    }

    /// `initialize` offering `encodings` (a JSON array) over `folders`
    /// (URIs; default: the repo), then `initialized`. Returns the result.
    rpc::JsonValue start(const std::string& encodings = R"(["utf-16"])",
                         std::vector<std::string> folders = {},
                         const std::string& text_document_caps =
                             R"({"documentSymbol":{"hierarchicalDocumentSymbolSupport":true}})") {
        start_server();
        if (folders.empty()) {
            folders.push_back(lsp::path_to_uri(fs::canonical(repo())));
        }
        std::string list;
        for (const auto& folder : folders) {
            list += (list.empty() ? "" : ",") + std::string(R"({"uri":")") + folder +
                    R"(","name":"w"})";
        }
        init_ = request("initialize", R"({"capabilities":{"general":{"positionEncodings":)" +
                                          encodings + R"(},"textDocument":)" + text_document_caps +
                                          R"(},"workspaceFolders":[)" + list + "]}");
        notify("initialized", "{}");
        return init_.result();
    }

    Reply request(const std::string& method, const std::string& params) {
        const std::int64_t id = ++next_id_;
        dispatcher_.receive(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":")" +
                            method + R"(","params":)" + params + "}");
        return await(id);
    }

    /// Sends a request without waiting; `await(id)` collects it.
    std::int64_t send(const std::string& method, const std::string& params) {
        const std::int64_t id = ++next_id_;
        dispatcher_.receive(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":")" +
                            method + R"(","params":)" + params + "}");
        return id;
    }

    Reply await(std::int64_t id) {
        const std::string body = log_.wait(
            [id](const rpc::JsonValue& m) {
                const auto got = m.field("id");
                return got.present() && !got.is_null() && got.as_int() == id &&
                       !m.field("method").present();
            },
            "response " + std::to_string(id));
        auto doc = std::make_shared<rpc::JsonDoc>(rpc::JsonDoc::parse(body));
        // `request(...).result()` borrows from a temporary Reply: the fixture
        // keeps every parsed reply alive for the test, so the borrow is safe.
        replies_.push_back(doc);
        return {std::move(doc)};
    }

    void notify(const std::string& method, const std::string& params) {
        dispatcher_.receive(R"({"jsonrpc":"2.0","method":")" + method + R"(","params":)" + params +
                            "}");
    }

    void open(const std::string& doc_uri, const std::string& text, const std::string& language = "",
              std::int64_t version = 1) {
        notify("textDocument/didOpen", R"({"textDocument":{"uri":")" + doc_uri +
                                           R"(","languageId":")" + language + R"(","version":)" +
                                           std::to_string(version) + R"(,"text":)" +
                                           json_string(text) + "}}");
    }

    /// Waits until every folder's index integrated the disk as it is now.
    void settle_index() {
        looks_.fetch_add(1);
        const auto ms = std::chrono::milliseconds{settle_limit}.count();
        const Reply r = request("ulsp/settle", R"({"timeoutMs":)" + std::to_string(ms) + "}");
        ASSERT_EQ(r.error(), 0) << r.message();
        ASSERT_TRUE(r.result().require("settled").as_bool());
    }

    /// The `publishDiagnostics` for `doc_uri` at `version`, after the debounce.
    std::shared_ptr<rpc::JsonDoc> diagnostics(const std::string& doc_uri, std::int64_t version) {
        // A request on the document's lane returns after its earlier
        // notifications ran: the debounce started before the clock moves.
        (void)request("textDocument/documentSymbol",
                      R"({"textDocument":{"uri":")" + doc_uri + R"("}})");
        clock_.advance(std::chrono::milliseconds{150});
        return published(doc_uri, version);
    }

    /// The same once the debounce is over: asks nothing, only waits.
    std::shared_ptr<rpc::JsonDoc> published(const std::string& doc_uri, std::int64_t version) {
        const std::string body =
            log_.wait(diagnostics_of(doc_uri, version),
                      "diagnostics for " + doc_uri + " v" + std::to_string(version));
        replies_.push_back(std::make_shared<rpc::JsonDoc>(rpc::JsonDoc::parse(body)));
        return replies_.back();
    }

    static std::function<bool(const rpc::JsonValue&)> diagnostics_of(std::string doc_uri,
                                                                     std::int64_t version) {
        return [doc_uri = std::move(doc_uri), version](const rpc::JsonValue& m) {
            const auto method = m.field("method");
            if (!method.present() || method.as_string() != "textDocument/publishDiagnostics") {
                return false;
            }
            const auto p = m.require("params");
            return p.require("uri").as_string() == doc_uri && p.field("version").present() &&
                   p.require("version").as_int() == version;
        };
    }

    /// The URI of each document that the answer to a rename edits. Whoever looks up the ones that
    /// it expects passes beside an edit of another.
    static std::set<std::string> changed(const Reply& r) {
        const auto changes = r.result().require("changes");
        std::set<std::string> out;
        auto each = yyjson_obj_iter_with(changes.raw());
        while (auto* const key = yyjson_obj_iter_next(&each)) {
            out.emplace(yyjson_get_str(key), yyjson_get_len(key));
        }
        return out;
    }

    static std::string json_string(const std::string& text) {
        rpc::MutDoc doc;
        return doc.write(doc.string(text));
    }

    static std::string position(std::uint32_t line, std::uint32_t character) {
        return R"({"line":)" + std::to_string(line) + R"(,"character":)" +
               std::to_string(character) + "}";
    }

    static std::string at(const std::string& doc_uri, std::uint32_t line, std::uint32_t character) {
        return R"({"textDocument":{"uri":")" + doc_uri + R"("},"position":)" +
               position(line, character) + "}";
    }

    TempDir scratch_;
    core::FakeClock clock_;
    /// What the workspaces read the time from; set while there is none.
    const core::Clock* host_clock_ = &clock_;
    /// Raised by `settle_index`; the watchers read it.
    std::atomic<std::uint64_t> looks_{0};
    /// Runs on the host thread as it begins to load an index; set while none is.
    std::function<void()> on_load_;
    /// Runs in each background extraction job before its file is parsed.
    indexer::ExtractFault extract_fault_;
    core::Logger logger_{quiet_log(), clock_};
    core::InteractivePool pool_{4};
    MessageLog log_;
    rpc::Dispatcher dispatcher_{rpc::Protocol::lsp, pool_, log_.sink(), logger_};
    std::function<void(std::string_view, const std::stop_token&)> on_request_;
    std::size_t index_threads_ = 2;
    std::size_t integrate_all_below_ = indexer::WorkspaceIndex::bulk_batch;
    session::ProcessInfo process_{"runner", 0, clock_.now(), &clock_};
    std::optional<session::WorkspaceRegistry> registry_;
    std::optional<session::Session> session_;
    std::optional<lsp::LspServer> server_; // after the dispatcher: drained first
    Reply init_;
    std::vector<std::shared_ptr<rpc::JsonDoc>> replies_;
    std::int64_t next_id_ = 0;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_LSP_LSP_FIXTURE_HPP
