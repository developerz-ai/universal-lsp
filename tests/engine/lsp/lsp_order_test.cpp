// Text a request must have: every edit sent before it, of whatever document it reads. An
// edit of one document is held here behind a request for that document, and what is sent
// after it, about another, either reads the first one too and waits, or does not and is
// answered. The held one is let go by the test, so no clock is read.
#include "../core/gate.hpp"
#include "lsp/ends.hpp"
#include "lsp/method_reads.hpp"
#include "lsp_fixture.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using lsp::detail::MethodReads;
using lsp::detail::Reads;

class LspOrder : public LspFixture {
protected:
    /// The method whose handler waits at the gate, for `held_uri_`'s lane.
    static constexpr std::string_view holding = "textDocument/foldingRange";

    LspOrder() {
        on_request_ = [this](std::string_view method, const std::stop_token& /*stop*/) {
            {
                const std::scoped_lock lock(mutex_);
                started_.emplace(method);
            }
            if (method == holding) {
                gate_.enter();
            }
        };
    }

    ~LspOrder() override {
        gate_.open();
        server_.reset(); // it calls `on_request_`, which is about members of this class
    }

    LspOrder(const LspOrder&) = delete;
    LspOrder& operator=(const LspOrder&) = delete;
    LspOrder(LspOrder&&) = delete;
    LspOrder& operator=(LspOrder&&) = delete;

    /// The fixture's files open, indexed.
    void begin(const std::string& capabilities = "{}") {
        start(R"(["utf-16"])", {}, capabilities);
        settle_index();
        open(used_in_, slurp(repo() / "src/main.ts"), "typescript", 7);
        open(declared_in_, slurp(repo() / "src/config.ts"), "typescript", 3);
        (void)request("textDocument/documentSymbol", document(used_in_));
    }

    static std::string document(const std::string& doc) {
        return R"({"textDocument":{"uri":")" + doc + R"("}})";
    }

    static std::string rename_at(const std::string& place) {
        return place.substr(0, place.size() - 1) + R"(,"newName":"loadConfig"})";
    }

    /// Sends an edit of `used_in_`, one more line at its top, that cannot be applied
    /// before the gate opens.
    void hold_an_edit() {
        (void)send(std::string(holding), document(used_in_));
        ASSERT_TRUE(gate_.holds(1, wait_limit));
        notify("textDocument/didChange",
               R"({"textDocument":{"uri":")" + used_in_ +
                   R"(","version":8},"contentChanges":[{"range":{"start":)" + position(0, 0) +
                   R"(,"end":)" + position(0, 0) + R"(},"text":"// a line\n"}]})");
    }

    /// The pool takes a session's messages in the order they came, and one worker is free
    /// for them while the gate holds the other: whatever was given to it before has begun.
    void answer_one_of_its_own() {
        ASSERT_EQ(request("textDocument/documentSymbol", document(uri("src/log.ts"))).error(), 0);
    }

    std::set<std::string> started() {
        const std::scoped_lock lock(mutex_);
        return started_;
    }

    static std::vector<std::uint32_t> lines(const rpc::JsonValue& edits) {
        std::vector<std::uint32_t> out;
        for (const auto& edit : edits.elements()) {
            out.push_back(edit.require("range").require("start").require("line").as_uint32());
        }
        std::ranges::sort(out);
        return out;
    }

    std::mutex mutex_;
    std::set<std::string> started_;
    Gate gate_;
    const std::string declared_in_ = uri("src/config.ts"); // parseConfig, at 1:17
    const std::string used_in_ = uri("src/main.ts");       // on lines 0 and 4
};

TEST_F(LspOrder, ARenameHasTheLinesOfAnEditOfAnotherDocumentSentBeforeIt) {
    begin();
    ASSERT_NO_FATAL_FAILURE(hold_an_edit());
    const auto rename = send("textDocument/rename", rename_at(at(declared_in_, 1, 17)));
    ASSERT_NO_FATAL_FAILURE(answer_one_of_its_own());
    EXPECT_FALSE(started().contains("textDocument/rename")) << "beside the edit before it";
    gate_.open();
    const Reply renamed = await(rename);
    ASSERT_EQ(renamed.error(), 0) << renamed.message();
    EXPECT_EQ(changed(renamed), (std::set{declared_in_, used_in_, uri("test/config.test.ts")}));
    EXPECT_EQ(lines(renamed.result().require("changes").require(used_in_)),
              (std::vector<std::uint32_t>{1, 5}));
}

// The table is what the handlers do, or an answer is of a text that is no more: see there
// what a new method has to say of itself.
TEST_F(LspOrder, WhatReadsOtherDocumentsWaitsForTheirEditsAndWhatDoesNotIsAnswered) {
    begin();
    ASSERT_NO_FATAL_FAILURE(hold_an_edit());
    std::set<std::string> own;
    std::set<std::string> every;
    std::vector<std::int64_t> sent;
    for (const MethodReads& row : lsp::detail::method_reads) {
        const std::string method(row.method);
        if (method == holding) {
            continue;
        }
        (row.reads == Reads::every ? every : own).insert(method);
        // Another document's lane for each kind: nothing here waits for its own.
        const std::string doc = row.reads == Reads::every ? declared_in_ : uri("src/log.ts");
        sent.push_back(send(
            method, R"({"textDocument":{"uri":")" + doc + R"("},"position":)" + position(1, 17) +
                        R"(,"range":{"start":)" + position(0, 0) + R"(,"end":)" + position(1, 0) +
                        R"(},"positions":[],"previousResultId":"","query":"config",)"
                        R"("newName":"loadConfig","item":{"data":{"folder":"",)"
                        R"("path":""}}})"));
    }
    ASSERT_NO_FATAL_FAILURE(answer_one_of_its_own());
    const auto before = started();
    for (const auto& method : own) {
        EXPECT_TRUE(before.contains(method)) << method << " waits for a document it does not read";
    }
    for (const auto& method : every) {
        EXPECT_FALSE(before.contains(method)) << method << " began beside an edit it reads";
    }
    gate_.open();
    for (const auto id : sent) {
        (void)await(id);
    }
    EXPECT_TRUE(std::ranges::includes(started(), every));
}

// Beside its lane's order: the position is one of the text before the edit.
TEST_F(LspOrder, AnImpactOfAPlaceIsOfTheTextItWasAskedIn) {
    begin();
    ASSERT_NO_FATAL_FAILURE(hold_an_edit());
    const auto impact = send("ulsp/impact", at(declared_in_, 1, 17));
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + declared_in_ +
                                         R"(","version":4},"contentChanges":[{"text":"\n\n"}]})");
    ASSERT_NO_FATAL_FAILURE(answer_one_of_its_own());
    gate_.open();
    const Reply asked = await(impact);
    ASSERT_EQ(asked.error(), 0) << asked.message();
    EXPECT_EQ(asked.result().require("seeds").as_int(), 1);
}

/// A workspace reads it whenever a request asks for its index: a place in the middle of one, where
/// a test can hold it.
class ClockThatIsRead final : public core::Clock {
public:
    explicit ClockThatIsRead(const core::Clock& clock) : clock_(clock) {}

    std::chrono::steady_clock::time_point now() const noexcept override {
        if (std::this_thread::get_id() == reader_ && --left_ == 0) {
            gate_.enter();
        }
        return clock_.now();
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return clock_.wall_now();
    }

    /// The thread that calls this is held when it reads the time for the `nth` time from now.
    void hold_at(int nth) {
        left_ = nth;
        reader_ = std::this_thread::get_id();
    }

    Gate& gate() const { return gate_; }

private:
    const core::Clock& clock_;
    std::atomic<std::thread::id> reader_{};
    mutable std::atomic<int> left_{0};
    mutable Gate gate_;
};

class LspRaced : public LspOrder {
protected:
    LspRaced() {
        host_clock_ = &read_;
        on_request_ = [this](std::string_view method, const std::stop_token& /*stop*/) {
            if (method == raced_) {
                read_.hold_at(reads_before_);
            }
        };
    }

    ~LspRaced() override {
        read_.gate().open();
        server_.reset();
        session_.reset();
        registry_.reset(); // the workspaces read `read_`
    }

    LspRaced(const LspRaced&) = delete;
    LspRaced& operator=(const LspRaced&) = delete;
    LspRaced(LspRaced&&) = delete;
    LspRaced& operator=(LspRaced&&) = delete;

    /// The answer to a request, and `act` in the middle of it: it is held when it reads the time
    /// for the `nth` time. It reads it twice whenever it asks for the index: first whether its
    /// folder is complete.
    Reply meanwhile(const std::string& method, const std::string& params, int nth,
                    const std::function<void()>& act) {
        raced_ = method;
        reads_before_ = nth;
        const auto id = send(method, params);
        EXPECT_TRUE(read_.gate().holds(1, wait_limit)) << method << " reads the time less often";
        act();
        read_.gate().open();
        return await(id);
    }

    /// The same behind an edit of `used_in_`.
    Reply edited_meanwhile(const std::string& method, const std::string& params, int nth) {
        return meanwhile(method, params, nth, [this] {
            notify("textDocument/didChange",
                   R"({"textDocument":{"uri":")" + used_in_ +
                       R"(","version":8},"contentChanges":[{"range":{"start":)" + position(0, 0) +
                       R"(,"end":)" + position(0, 0) + R"(},"text":"// a line\n"}]})");
            (void)request("textDocument/documentSymbol", document(used_in_)); // once it is made
        });
    }

    ClockThatIsRead read_{clock_};
    std::string raced_;
    int reads_before_ = 0;
};

TEST_F(LspRaced, ARenameThatAnEditCameBehindIsAskedAgain) {
    begin();
    const auto rename = rename_at(at(declared_in_, 1, 17));
    EXPECT_EQ(edited_meanwhile("textDocument/rename", rename, 4).error(),
              static_cast<std::int64_t>(rpc::ErrorCode::content_modified));
    EXPECT_EQ(request("textDocument/rename", rename).error(), 0);
}

TEST_F(LspRaced, AMoveOfAFileThatAnEditCameBehindIsAskedAgain) {
    begin();
    const auto move = R"({"files":[{"oldUri":")" + declared_in_ + R"(","newUri":")" +
                      uri("src/conf.ts") + R"("}]})";
    EXPECT_EQ(edited_meanwhile("workspace/willRenameFiles", move, 3).error(),
              static_cast<std::int64_t>(rpc::ErrorCode::content_modified));
    EXPECT_EQ(request("workspace/willRenameFiles", move).error(), 0);
}

// Nobody imported it when its importers were read. What was typed behind that may.
TEST_F(LspRaced, AMoveThatWritesNothingIsAskedAgainToo) {
    begin();
    const auto move = R"({"files":[{"oldUri":")" + uri("README.md") + R"(","newUri":")" +
                      uri("docs/README.md") + R"("}]})";
    EXPECT_EQ(edited_meanwhile("workspace/willRenameFiles", move, 3).error(),
              static_cast<std::int64_t>(rpc::ErrorCode::content_modified));
    const Reply again = request("workspace/willRenameFiles", move);
    EXPECT_EQ(again.error(), 0) << again.message();
    EXPECT_TRUE(again.result().is_null());
}

// Each file that is written publishes the index anew, also one of which nothing is indexed: it is
// the same index. The function is in the buffer alone, and its rename asks for the index each time.
TEST_F(LspRaced, ARenameIsNotAskedAgainForAFileOfWhichNothingIsIndexed) {
    begin();
    const auto text = slurp(repo() / "src/main.ts");
    notify("textDocument/didChange",
           R"({"textDocument":{"uri":")" + used_in_ +
               R"(","version":8},"contentChanges":[{"text":)" +
               json_string("function moor() { return 1; }\nmoor();\n" + text) + "}]}");
    const auto& host = session_->workspace("");
    const auto before = host.latest();
    const Reply renamed =
        meanwhile("textDocument/rename", rename_at(at(used_in_, 0, 10)), 12, [this] {
            spit(repo() / "bun.lock", "{}\n");
            settle_index();
        });
    EXPECT_NE(host.latest(), before);
    ASSERT_EQ(renamed.error(), 0) << renamed.message();
    EXPECT_EQ(changed(renamed), std::set{used_in_});
    EXPECT_EQ(lines(renamed.result().require("changes").require(used_in_)),
              (std::vector<std::uint32_t>{0, 1}));
}

TEST_F(LspOrder, ADefinitionIsTheSameOneInAnIndexThatWasPublishedAnew) {
    begin();
    const auto snap = session_->workspace("").latest();
    const auto rows = snap->exact("parseConfig");
    ASSERT_FALSE(rows.empty());
    using indexer::IndexSnapshot;
    // One is what a saved cache makes of it: the model is copied to hold the search that was
    // written.
    const std::vector published{
        IndexSnapshot::restatus(*snap, snap->status()),
        IndexSnapshot::make(std::make_shared<const indexer::ReadModel>(snap->model()),
                            snap->status(), snap.get(), snap->shared_languages())};
    using lsp::detail::Symbol;
    const Symbol one{.folder = {}, .snap = snap, .row = rows.front(), .view = {}, .name = {}};
    const Symbol file{.folder = {}, .snap = snap, .view = {}, .name = {}, .module = 0};
    for (const auto& again : published) {
        EXPECT_TRUE(lsp::detail::same_index(snap, again));
        const Symbol other{
            .folder = {}, .snap = again, .row = rows.front(), .view = {}, .name = {}};
        EXPECT_TRUE(lsp::detail::same_definition(one, other));
        const Symbol same{.folder = {}, .snap = again, .view = {}, .name = {}, .module = 0};
        EXPECT_TRUE(lsp::detail::same_definition(file, same));
    }
    EXPECT_FALSE(lsp::detail::same_definition(one, file));
}

TEST_F(LspOrder, ARenameNamesTheVersionOfEachDocumentToAClientThatTakesIt) {
    // The fixture puts this where `textDocument`'s capabilities go.
    begin(R"({},"workspace":{"workspaceEdit":{"documentChanges":true}})");
    const Reply renamed = request("textDocument/rename", rename_at(at(used_in_, 4, 18)));
    ASSERT_EQ(renamed.error(), 0) << renamed.message();
    EXPECT_FALSE(renamed.result().field("changes").present()) << "a client applies one of the two";
    std::map<std::string, std::string> versions;
    std::map<std::string, std::size_t> edits;
    for (const auto& change : renamed.result().require("documentChanges").elements()) {
        const auto document = change.require("textDocument");
        const std::string doc(document.require("uri").as_string());
        const auto version = document.require("version");
        versions[doc] = version.is_null() ? "none" : std::to_string(version.as_int());
        edits[doc] = change.require("edits").elements().size();
    }
    const std::string closed = uri("test/config.test.ts");
    EXPECT_EQ(versions, (std::map<std::string, std::string>{
                            {used_in_, "7"}, {declared_in_, "3"}, {closed, "none"}}));
    EXPECT_EQ(edits,
              (std::map<std::string, std::size_t>{{used_in_, 2}, {declared_in_, 1}, {closed, 2}}));
}

} // namespace
} // namespace ulsp::test
