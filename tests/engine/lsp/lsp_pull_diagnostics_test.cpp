// A client that asks for diagnostics itself (`textDocument/diagnostic`): it has the answer for the
// text it sent without the wait of a push, is pushed none beside it, and is told to ask again when
// the index has more to say.
#include "../core/gate.hpp"
#include "lsp_fixture.hpp"

#include <memory>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

const std::string kPulls = R"({"diagnostic":{"dynamicRegistration":false}})";

class LspPullDiagnostics : public LspFixture {
protected:
    /// The session of a client with these capabilities (JSON objects).
    void start_client(const std::string& text_document, const std::string& workspace = "{}") {
        start_server();
        const auto folder = lsp::path_to_uri(fs::canonical(repo()));
        init_ = request("initialize", R"({"capabilities":{"textDocument":)" + text_document +
                                          R"(,"workspace":)" + workspace +
                                          R"(},"workspaceFolders":[{"uri":")" + folder +
                                          R"(","name":"w"}]})");
        notify("initialized", "{}");
    }

    Reply pull(const std::string& doc_uri, const std::string& previous = "") {
        return request("textDocument/diagnostic",
                       R"({"textDocument":{"uri":")" + doc_uri + "\"}" +
                           (previous.empty() ? "" : R"(,"previousResultId":")" + previous + "\"") +
                           "}");
    }

    static std::vector<std::string> codes(const Reply& report) {
        EXPECT_EQ(report.error(), 0) << report.message();
        EXPECT_EQ(report.result().require("kind").as_string(), "full");
        std::vector<std::string> out;
        for (const auto& item : report.result().require("items").elements()) {
            out.emplace_back(item.require("code").as_string());
        }
        return out;
    }

    static std::string id_of(const Reply& report) {
        return std::string(report.result().require("resultId").as_string());
    }

    void change(const std::string& doc_uri, std::int64_t version, const std::string& text) {
        notify("textDocument/didChange", R"({"textDocument":{"uri":")" + doc_uri +
                                             R"(","version":)" + std::to_string(version) +
                                             R"(},"contentChanges":[{"text":)" + json_string(text) +
                                             "}]}");
    }

    static bool sent(const rpc::JsonValue& message, std::string_view method) {
        const auto field = message.field("method");
        return field.present() && field.as_string() == method;
    }

    static bool is_push(const rpc::JsonValue& message) {
        return sent(message, "textDocument/publishDiagnostics");
    }

    static bool is_refresh(const rpc::JsonValue& message) {
        return sent(message, "workspace/diagnostic/refresh");
    }

    const std::vector<std::string> none;
    const std::vector<std::string> syntax{"syntax"};
};

TEST_F(LspPullDiagnostics, AreOfTheTextThatWasSentLastWithNoWait) {
    start_client(kPulls);
    const auto provider = init_.result().require("capabilities").require("diagnosticProvider");
    EXPECT_FALSE(provider.require("workspaceDiagnostics").as_bool());
    const auto u = uri("pkg/broken.py");
    open(u, "x = (1\n", "python");
    const Reply broken = pull(u); // the clock stands still
    EXPECT_EQ(codes(broken), syntax);
    const auto items = broken.result().require("items").elements();
    EXPECT_EQ(items[0].require("severity").as_int(), 1);
    EXPECT_EQ(items[0].require("source").as_string(), "ulsp");
    EXPECT_EQ(items[0].require("range").require("start").require("line").as_int(), 0);
    change(u, 2, "x = (1)\n");
    EXPECT_EQ(codes(pull(u)), none);
}

TEST_F(LspPullDiagnostics, AreNotSentAgainWhereTheClientHasThem) {
    start_client(kPulls);
    const auto u = uri("pkg/broken.py");
    open(u, "x = (1\n", "python");
    const std::string first = id_of(pull(u));
    const Reply again = pull(u, first);
    EXPECT_EQ(again.result().require("kind").as_string(), "unchanged");
    EXPECT_EQ(id_of(again), first);
    EXPECT_FALSE(again.result().field("items").present());
    change(u, 2, "\nx = (1\n");
    const Reply moved = pull(u, first);
    EXPECT_EQ(codes(moved), syntax);
    EXPECT_NE(id_of(moved), first);
    change(u, 3, "x = 1\n");
    const std::string clean = id_of(pull(u, first));
    change(u, 4, "x = 1\ny = 2\n");
    EXPECT_EQ(pull(u, clean).result().require("kind").as_string(), "unchanged")
        << "another text with the same to say of it";
    change(u, 5, "x = (1\n");
    EXPECT_EQ(codes(pull(u, "of another session")), syntax);
}

// No language claims it: there is nothing to say, and a report is an object all the same.
TEST_F(LspPullDiagnostics, OfPlainTextAreAnEmptyReport) {
    start_client(kPulls);
    const auto u = uri("notes.plain");
    open(u, "x = (1\n", "plaintext");
    EXPECT_EQ(codes(pull(u)), none);
}

// It may ask without having said that it does: the pushed ones are what it goes by.
TEST_F(LspPullDiagnostics, AClientThatDoesNotAnnounceThemIsPushedToAsEver) {
    start_client("{}");
    const auto u = uri("pkg/broken.py");
    open(u, "x = (1\n", "python");
    EXPECT_EQ(codes(pull(u)), syntax);
    EXPECT_EQ(diagnostics(u, 1)->root().require("params").require("diagnostics").elements().size(),
              1U);
}

/// A rule that `src/log.ts` breaks: only the index knows.
class LspPullLayers : public LspPullDiagnostics {
protected:
    void SetUp() override {
        spit(repo() / "ulsp.toml", "[layers.app]\npaths = [\"src/main.ts\"]\nmay_use = [\"util\"]\n"
                                   "[layers.util]\npaths = [\"src/log.ts\"]\n");
    }

    const std::string refreshes_ = R"({"diagnostics":{"refreshSupport":true}})";
    const std::string log_ts_ = uri("src/log.ts");
    const std::vector<std::string> both{"layer", "layer"}; // its import, and its call
};

TEST_F(LspPullLayers, TheClientAsksAgainOnceTheIndexHasMoreToSay) {
    const auto held = std::make_shared<Gate>();
    extract_fault_ = [held](const std::string&) { held->enter(); };
    start_client(kPulls, refreshes_);
    const Opener on_the_way_out(held);
    ASSERT_TRUE(held->holds(1, wait_limit));
    const auto broken = uri("pkg/broken.py");
    open(broken, "x = (1\n", "python");
    open(log_ts_, slurp(repo() / "src/log.ts"), "typescript");
    EXPECT_EQ(codes(pull(broken)), syntax);
    const Reply early = pull(log_ts_);
    EXPECT_EQ(codes(early), none);
    held->open();
    (void)log_.wait(is_refresh, "the server asks the client to ask again");
    EXPECT_EQ(codes(pull(log_ts_, id_of(early))), both);
}

// An edit takes the warnings away, for they are of the text on the disk; the save, which changes
// nothing in the buffer, has them back. A client that asks after edits alone would not see them
// again.
TEST_F(LspPullLayers, TheClientAsksAgainWhenASaveBringsThemBack) {
    start_client(kPulls, refreshes_);
    settle_index();
    const std::string text = slurp(repo() / "src/log.ts");
    open(log_ts_, text, "typescript");
    EXPECT_EQ(codes(pull(log_ts_)), both);
    change(log_ts_, 2, text + "// said\n");
    EXPECT_EQ(codes(pull(log_ts_)), none);
    spit(repo() / "src/log.ts", text + "// said\n");
    settle_index();
    notify("textDocument/didSave", R"({"textDocument":{"uri":")" + log_ts_ + R"("}})");
    // On the document's lane: the save is done when it is answered.
    (void)request("textDocument/documentSymbol",
                  R"({"textDocument":{"uri":")" + log_ts_ + R"("}})");
    clock_.advance(std::chrono::milliseconds{150});
    (void)log_.wait(is_refresh, "the server asks the client to ask again");
    EXPECT_EQ(codes(pull(log_ts_)), both);
    // The thread that would have pushed is the one that asked for this.
    EXPECT_EQ(log_.count(is_push), 0U) << "the client asks for them";
    EXPECT_EQ(log_.count(is_refresh), 1U);
}

} // namespace
} // namespace ulsp::test
