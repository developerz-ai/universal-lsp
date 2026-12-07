#include "../rpc/harness.hpp"
#include "engine/lsp/server.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace {

using ulsp::lsp::LanguageTier;
using ulsp::lsp::LspServer;
using ulsp::lsp::Tier;
using ulsp::rpc::ErrorCode;
using ulsp::rpc::MutDoc;
using ulsp::rpc::MutVal;
using ulsp::rpc::Protocol;
using ulsp::test::error_code;
using ulsp::test::Harness;
using ulsp::test::parse;
using ulsp::text::PositionEncoding;

constexpr std::string_view uri = "file:///w/a.txt";

struct Edit {
    std::uint32_t start_line, start_char, end_line, end_char;
    std::string text;
};

std::string notification(MutDoc& doc, std::string_view method, MutVal params) {
    MutVal message = doc.object();
    doc.set(message, "jsonrpc", doc.string("2.0"));
    doc.set(message, "method", doc.string(method));
    doc.set(message, "params", params);
    return doc.write(message);
}

MutVal position(MutDoc& doc, std::uint32_t line, std::uint32_t character) {
    MutVal p = doc.object();
    doc.set(p, "line", doc.integer(line));
    doc.set(p, "character", doc.integer(character));
    return p;
}

std::string did_open(std::string_view text) {
    MutDoc doc;
    MutVal item = doc.object();
    doc.set(item, "uri", doc.string(uri));
    doc.set(item, "languageId", doc.string("plaintext"));
    doc.set(item, "version", doc.integer(1));
    doc.set(item, "text", doc.string(text));
    MutVal params = doc.object();
    doc.set(params, "textDocument", item);
    return notification(doc, "textDocument/didOpen", params);
}

/// `edits` without a range (end_line == UINT32_MAX) replace the whole text.
std::string did_change(std::int64_t version, const std::vector<Edit>& edits) {
    MutDoc doc;
    MutVal id = doc.object();
    doc.set(id, "uri", doc.string(uri));
    doc.set(id, "version", doc.integer(version));
    MutVal changes = doc.array();
    for (const Edit& edit : edits) {
        MutVal change = doc.object();
        if (edit.end_line != UINT32_MAX) {
            MutVal range = doc.object();
            doc.set(range, "start", position(doc, edit.start_line, edit.start_char));
            doc.set(range, "end", position(doc, edit.end_line, edit.end_char));
            doc.set(change, "range", range);
        }
        doc.set(change, "text", doc.string(edit.text));
        doc.push(changes, change);
    }
    MutVal params = doc.object();
    doc.set(params, "textDocument", id);
    doc.set(params, "contentChanges", changes);
    return notification(doc, "textDocument/didChange", params);
}

/// A session past `initialize` that offered `encodings` (a JSON array, or empty for none).
struct Session {
    explicit Session(const std::string& encodings, std::vector<LanguageTier> tiers = {})
        : server(h.dispatcher, std::move(tiers)) {
        const std::string capabilities =
            encodings.empty() ? "{}" : R"({"general":{"positionEncodings":)" + encodings + "}}";
        h.send(
            R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"capabilities":)" +
            capabilities +
            R"(,"workspaceFolders":[{"uri":"file:///w","name":"w"},{"uri":"file:///v","name":"v"}]}})");
        init_response = h.out.wait_for(1)[0];
        h.send(R"({"jsonrpc":"2.0","method":"initialized","params":{}})");
    }

    std::optional<std::string> text() const { return server.documents().text(uri); }

    Harness h{Protocol::lsp};
    LspServer server;
    std::string init_response;
};

std::string negotiated(const std::string& response) {
    const auto doc = parse(response);
    return std::string(doc.root()
                           .require("result")
                           .require("capabilities")
                           .require("positionEncoding")
                           .as_string());
}

TEST(EngineLspServer, NegotiatesUtf8ThenUtf32ElseUtf16) {
    EXPECT_EQ(negotiated(Session(R"(["utf-16","utf-8"])").init_response), "utf-8");
    EXPECT_EQ(negotiated(Session(R"(["utf-32","utf-16"])").init_response), "utf-32");
    EXPECT_EQ(negotiated(Session(R"(["utf-16"])").init_response), "utf-16");
    EXPECT_EQ(negotiated(Session(R"(["x-unknown"])").init_response), "utf-16");
    EXPECT_EQ(negotiated(Session("").init_response), "utf-16");
    EXPECT_EQ(Session(R"(["utf-8"])").server.encoding(), PositionEncoding::utf8);
}

TEST(EngineLspServer, AdvertisesIncrementalSyncAndTheTierTable) {
    const Session s("", {{"python", Tier::structure}});
    const auto doc = parse(s.init_response);
    const auto result = doc.root().require("result");
    const auto capabilities = result.require("capabilities");
    EXPECT_EQ(capabilities.require("textDocumentSync").require("change").as_int(), 2);
    const auto languages =
        capabilities.require("experimental").require("ulsp").require("languages").elements();
    ASSERT_EQ(languages.size(), 1U);
    EXPECT_EQ(languages[0].require("languageId").as_string(), "python");
    EXPECT_EQ(languages[0].require("tier").as_string(), "structure");
    EXPECT_EQ(result.require("serverInfo").require("name").as_string(), "ulsp");
    // Nothing the engine cannot answer yet is claimed.
    EXPECT_FALSE(capabilities.field("hoverProvider").present());
}

TEST(EngineLspServer, CapturesWorkspaceFolders) {
    const Session s("");
    ASSERT_EQ(s.server.workspace_folders().size(), 2U);
    EXPECT_EQ(s.server.workspace_folders()[1].uri, "file:///v");
    EXPECT_EQ(s.server.workspace_folders()[1].name, "v");
}

TEST(EngineLspServer, ShutdownThenExitIsACleanExit) {
    Session s("");
    bool exited = false;
    s.h.dispatcher.on_exit([&] { exited = true; });
    s.h.send(R"({"jsonrpc":"2.0","id":2,"method":"shutdown"})");
    EXPECT_EQ(s.h.out.wait_for(2)[1], R"({"jsonrpc":"2.0","id":2,"result":null})");
    s.h.send(R"({"jsonrpc":"2.0","id":3,"method":"initialize","params":{}})");
    EXPECT_EQ(error_code(s.h.out.wait_for(3)[2]), static_cast<int>(ErrorCode::invalid_request));
    s.h.send(R"({"jsonrpc":"2.0","method":"exit"})");
    EXPECT_TRUE(exited);
    EXPECT_EQ(s.h.dispatcher.lifecycle().exit_code(), 0);
}

TEST(EngineLspServer, ExitWithoutShutdownIsExitCodeOne) {
    Session s("");
    s.h.send(R"({"jsonrpc":"2.0","method":"exit"})");
    EXPECT_EQ(s.h.dispatcher.lifecycle().exit_code(), 1);
}

// "a😀b\r\nc\n": 'b' is UTF-8 column 5, UTF-16 column 3, UTF-32 column 2.
TEST(EngineLspServer, IncrementalEditPastAnEmojiInEveryEncoding) {
    const std::string text = "a\xF0\x9F\x98\x80"
                             "b\r\nc\n";

    struct Case {
        const char* offered;
        std::uint32_t column;
    };

    for (const Case c :
         {Case{R"(["utf-8"])", 5}, Case{R"(["utf-16"])", 3}, Case{R"(["utf-32"])", 2}}) {
        Session s(c.offered);
        s.h.send(did_open(text));
        s.h.send(did_change(2, {{0, c.column, 0, c.column + 1, "X"}}));
        s.h.settle();
        EXPECT_EQ(s.text(), "a\xF0\x9F\x98\x80"
                            "X\r\nc\n")
            << c.offered;
        EXPECT_EQ(s.server.documents().version(uri), 2) << c.offered;
    }
}

TEST(EngineLspServer, AColumnPastTheLineClampsBeforeTheCrlf) {
    Session s(R"(["utf-16"])");
    s.h.send(did_open("ab\r\ncd"));
    s.h.send(did_change(2, {{0, 99, 0, 99, "!"}}));
    s.h.settle();
    EXPECT_EQ(s.text(), "ab!\r\ncd");
}

TEST(EngineLspServer, AnEditAcrossTheCrlfJoinsTheLines) {
    Session s(R"(["utf-16"])");
    s.h.send(did_open("ab\r\ncd"));
    s.h.send(did_change(2, {{0, 2, 1, 0, ""}}));
    s.h.settle();
    EXPECT_EQ(s.text(), "abcd");
}

TEST(EngineLspServer, HalfASurrogatePairIsRejectedAndTheDocumentKept) {
    Session s(R"(["utf-16"])");
    const std::string text = "a\xF0\x9F\x98\x80"
                             "b";
    s.h.send(did_open(text));
    s.h.send(did_change(2, {{0, 0, 0, 1, "Z"}, {0, 2, 0, 2, "!"}})); // second lands mid-emoji
    s.h.settle();
    EXPECT_EQ(s.text(), text);
    EXPECT_EQ(s.server.documents().version(uri), 1);
}

TEST(EngineLspServer, ChangesApplyInOrderAndFullTextReplaces) {
    Session s(R"(["utf-8"])");
    s.h.send(did_open("x"));
    s.h.send(did_change(2, {{0, 0, 0, 0, "1"}, {0, 0, 0, 0, "2"}}));
    s.h.send(did_change(3, {{0, 3, 0, 3, "\n"}, {1, 0, 1, 0, "y"}}));
    s.h.settle();
    EXPECT_EQ(s.text(), "21x\ny");
    s.h.send(did_change(4, {{0, 0, UINT32_MAX, 0, "fresh"}}));
    s.h.settle();
    EXPECT_EQ(s.text(), "fresh");
}

TEST(EngineLspServer, AStaleVersionIsRejected) {
    Session s(R"(["utf-8"])");
    s.h.send(did_open("x"));
    s.h.send(did_change(1, {{0, 0, 0, 0, "no"}}));
    s.h.settle();
    EXPECT_EQ(s.text(), "x");
}

TEST(EngineLspServer, DidCloseForgetsTheDocument) {
    Session s(R"(["utf-8"])");
    s.h.send(did_open("x"));
    s.h.send(
        R"({"jsonrpc":"2.0","method":"textDocument/didClose","params":{"textDocument":{"uri":"file:///w/a.txt"}}})");
    s.h.settle();
    EXPECT_FALSE(s.text().has_value());
}

} // namespace
