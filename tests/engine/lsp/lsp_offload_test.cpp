// An editor left open on a project nobody works on (docs/engine/daemon.md,
// "Idle offload"): its workspace is unloaded under the attached session, and the
// next request answers as if nothing had happened — from the disk as it is now,
// and from every open buffer as the user left it, saved or not.
#include "../daemon/repo_fixture.hpp"
#include "engine/mcp/tool_env.hpp"
#include "lsp_fixture.hpp"

#include <atomic>
#include <future>
#include <memory>
#include <set>

namespace ulsp::test {
namespace {

class LspOffload : public LspFixture {
protected:
    void SetUp() override {
        on_request_ = [publishing = publishing_](std::string_view method, const std::stop_token&) {
            if (method == "textDocument/publishDiagnostics") {
                publishing->fetch_add(1);
            }
        };
        spit(repo() / "src/probe.ts",
             "export function layered(): number { return 1; }\n"
             "export function indexedUser(): number { return layered(); }\n");
        start();
        settle_index();
    }

    /// Diagnostics that went on to look at the index. Shared: the server
    /// outlives this class's own members.
    std::shared_ptr<std::atomic<int>> publishing_ = std::make_shared<std::atomic<int>>(0);

    session::WorkspaceHost& host() { return session_->workspace(""); }

    /// An hour without a request: unloaded, the session still attached.
    void offload() {
        clock_.advance(std::chrono::hours{1});
        ASSERT_EQ(registry_->tick(true), 1U);
        ASSERT_EQ(host().state(), session::HostState::evicted);
        ASSERT_GE(host().sessions(), 1U);
    }

    std::set<std::string> symbol_files(const std::string& query) {
        std::set<std::string> files;
        for (const auto& hit :
             request("workspace/symbol", R"({"query":")" + query + R"("})").result().elements()) {
            files.emplace(hit.require("location").require("uri").as_string());
        }
        return files;
    }

    /// Lines of `doc` that refer to the `layered` defined on its second line.
    std::set<std::int64_t> reference_lines(const std::string& doc) {
        std::set<std::int64_t> lines;
        const Reply r = request("textDocument/references",
                                R"({"textDocument":{"uri":")" + doc + R"("},"position":)" +
                                    position(1, 17) + R"(,"context":{"includeDeclaration":true}})");
        for (const auto& ref : r.result().elements()) {
            lines.insert(ref.require("range").require("start").require("line").as_int());
        }
        return lines;
    }

    std::string dump_symbols(const std::string& doc) {
        const Reply r =
            request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + doc + R"("}})");
        rpc::MutDoc out;
        return out.write(out.copy(r.result()));
    }

    std::string folder_state() {
        const Reply r = request("ulsp/status", "{}");
        return std::string(
            r.result().require("folders").elements().at(0).require("state").as_string());
    }
};

TEST_F(LspOffload, TheNextRequestReloadsAndSeesWhatChangedOnDisk) {
    offload();
    spit(repo() / "src/probe.ts", "export function movedOn(): number { return 1; }\n");
    spit(repo() / "src/arrived.ts", "export function arrivedLater(): void {}\n");
    const auto asked = std::chrono::steady_clock::now();
    auto arrived = symbol_files("arrivedLater");
    if (std::chrono::steady_clock::now() - asked >= mcp::default_deadline) {
        // A sanitizer build on a busy machine: the request was answered at its
        // deadline, from the cached state, and the catch-up is still running.
        settle_index();
        arrived = symbol_files("arrivedLater");
    }
    EXPECT_EQ(arrived, std::set<std::string>{uri("src/arrived.ts")});
    EXPECT_EQ(symbol_files("movedOn"), std::set<std::string>{uri("src/probe.ts")});
    EXPECT_EQ(symbol_files("layered").count(uri("src/probe.ts")), 0U);
    EXPECT_TRUE(host().loaded());
}

TEST_F(LspOffload, AnUnsavedBufferSurvivesAndStillWinsOverTheDisk) {
    const auto doc = uri("src/probe.ts");
    const std::string unsaved = "// an unsaved line\n"
                                "export function layered(): number { return 1; }\n"
                                "export function indexedUser(): number { return layered(); }\n"
                                "export function onlyInTheBuffer(): number { return layered(); }\n";
    open(doc, unsaved, "typescript");
    (void)diagnostics(doc, 1); // published: nothing of the opening is still under way
    const auto before = reference_lines(doc);
    EXPECT_EQ(before, (std::set<std::int64_t>{1, 2, 3})) << "the one nobody saved yet as well";
    offload();

    // Navigation goes through the reloaded index, placed by the buffer's lines.
    const auto defs = request("textDocument/definition", at(doc, 3, 53)).result().elements();
    ASSERT_EQ(defs.size(), 1U);
    EXPECT_EQ(defs[0].require("uri").as_string(), doc);
    EXPECT_EQ(defs[0].require("range").require("start").require("line").as_int(), 1);
    EXPECT_EQ(reference_lines(doc), before) << "the same answer as before the offload";
    EXPECT_TRUE(host().loaded());
    EXPECT_NE(dump_symbols(doc).find("onlyInTheBuffer"), std::string::npos);

    // And edits made after the reload build on the unsaved text.
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + doc +
                                         R"(","version":2},"contentChanges":[{"range":{"start":)" +
                                         position(0, 0) + R"(,"end":)" + position(1, 0) +
                                         R"(},"text":""}]})");
    const auto moved = request("textDocument/definition", at(doc, 2, 53)).result().elements();
    ASSERT_EQ(moved.size(), 1U);
    EXPECT_EQ(moved[0].require("range").require("start").require("line").as_int(), 0);
}

TEST_F(LspOffload, EditingWakesTheWorkspaceBeforeAnythingIsAsked) {
    const auto doc = uri("src/probe.ts");
    open(doc, slurp(repo() / "src/probe.ts"), "typescript");
    (void)diagnostics(doc, 1);
    offload();
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + doc +
                                         R"(","version":2},"contentChanges":[{"range":{"start":)" +
                                         position(0, 0) + R"(,"end":)" + position(0, 0) +
                                         R"(},"text":"\n"}]})");
    // The clock stands still: diagnostics, which read the index too, stay pending.
    EXPECT_TRUE(wait_until([this] { return host().loaded(); }));
}

// Diagnostics due after the project was left alone: published, not a use.
TEST_F(LspOffload, PendingDiagnosticsNeitherKeepItLoadedNorReloadIt) {
    const auto doc = uri("src/probe.ts");
    open(doc, slurp(repo() / "src/probe.ts"), "typescript");
    (void)dump_symbols(doc); // answered after the opening: the debounce has started
    offload();
    (void)published(doc, 1);
    EXPECT_EQ(folder_state(), "evicted");
    EXPECT_EQ(host().unloads(), 1U);
}

// After an edit they wait for its reload: the index's own are not lost.
TEST_F(LspOffload, DiagnosticsOfAnEditWaitForItsReload) {
    spit(repo() / "ulsp.toml", "[layers.app]\npaths = [\"src/main.ts\"]\nmay_use = [\"util\"]\n"
                               "[layers.util]\npaths = [\"src/log.ts\"]\n");
    settle_index();
    const auto doc = uri("src/log.ts");
    const std::string text = slurp(repo() / "src/log.ts");
    const auto layer_warnings = [](const rpc::JsonDoc& message) {
        std::size_t found = 0;
        for (const auto& item :
             message.root().require("params").require("diagnostics").elements()) {
            found += item.require("code").as_string() == "layer" ? 1U : 0U;
        }
        return found;
    };
    open(doc, text, "typescript");
    const auto before = layer_warnings(*diagnostics(doc, 1));
    ASSERT_GT(before, 0U) << "the index's to give";
    offload();

    // Shared with the callback, which may come after this test gave up; leaving
    // the test breaks `release`, and that lets the host go on.
    const auto loading = std::make_shared<std::promise<void>>();
    std::promise<void> release;
    on_load_ = [loading, released = release.get_future().share()] {
        loading->set_value();
        released.wait();
    };
    const int published_before = publishing_->load();
    // The text as it is on disk: the index's warnings describe it.
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + doc +
                                         R"(","version":2},"contentChanges":[{"text":)" +
                                         json_string(text) + "}]}");
    ASSERT_EQ(loading->get_future().wait_for(wait_limit), std::future_status::ready);
    // No request may tell when the debounce has begun: the clock moves until it is over.
    ASSERT_TRUE(wait_until([&] {
        clock_.advance(std::chrono::milliseconds{150});
        return publishing_->load() > published_before;
    }));
    const auto sent = [&] { return log_.has(diagnostics_of(doc, 2)); };
    EXPECT_FALSE(wait_until(sent, std::chrono::milliseconds{300})) << "before the reload is done";
    release.set_value();
    EXPECT_EQ(layer_warnings(*published(doc, 2)), before);
}

TEST_F(LspOffload, StatusAndWatchedFileHintsNeitherKeepItLoadedNorReloadIt) {
    clock_.advance(std::chrono::hours{1});
    const auto hint = R"({"changes":[{"uri":")" + uri("src/probe.ts") + R"(","type":2}]})";
    notify("workspace/didChangeWatchedFiles", hint);
    EXPECT_EQ(folder_state(), "ready");
    ASSERT_EQ(registry_->tick(true), 1U);
    EXPECT_EQ(folder_state(), "evicted");
    notify("workspace/didChangeWatchedFiles", hint);
    EXPECT_EQ(folder_state(), "evicted");
    EXPECT_FALSE(host().loaded());
}

// A request the open buffer alone answers is the project in use all the same.
TEST_F(LspOffload, ARequestThatNeedsNoIndexCountsAsUse) {
    const auto doc = uri("src/probe.ts");
    open(doc, slurp(repo() / "src/probe.ts"), "typescript");
    (void)diagnostics(doc, 1); // reads the index, a use of its own: before the hour
    clock_.advance(std::chrono::hours{1});
    (void)request("textDocument/foldingRange", R"({"textDocument":{"uri":")" + doc + R"("}})");
    EXPECT_EQ(registry_->tick(true), 0U);
}

// The budget evicts under an attached session too: the same reload, not answers
// from the open documents alone for the rest of the session.
TEST_F(LspOffload, AWorkspaceEvictedForMemoryReloadsToo) {
    host().evict().get();
    EXPECT_EQ(symbol_files("layered").count(uri("src/probe.ts")), 1U);
}

} // namespace
} // namespace ulsp::test
