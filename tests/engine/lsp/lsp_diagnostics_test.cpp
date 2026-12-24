// Diagnostics are published from one thread per session: what one document meets costs no
// other its own, and what is said of a document is never said after it closed.
#include "../core/gate.hpp"
#include "lsp/features.hpp"
#include "lsp_fixture.hpp"

#include <atomic>
#include <memory>
#include <stdexcept>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace ulsp::test {
namespace {

constexpr std::string_view publish = "textDocument/publishDiagnostics";

class LspDiagnostics : public LspFixture {
protected:
    std::string change(const std::string& doc_uri, std::int64_t version, const std::string& text) {
        return R"({"textDocument":{"uri":")" + doc_uri + R"(","version":)" +
               std::to_string(version) + R"(},"contentChanges":[{"text":)" + json_string(text) +
               "}]}";
    }

    /// The codes published for `doc_uri` at `version`.
    std::vector<std::string> codes(const std::string& doc_uri, std::int64_t version) {
        std::vector<std::string> out;
        const auto message = diagnostics(doc_uri, version);
        for (const auto& item :
             message->root().require("params").require("diagnostics").elements()) {
            out.emplace_back(item.require("code").as_string());
        }
        return out;
    }

    const std::vector<std::string> syntax{"syntax"};
};

// What the index has to add fails, whatever the reason: the document's own errors are still
// told, and so are the ones of every version after it.
TEST_F(LspDiagnostics, WhatTheIndexCannotSayHoldsBackNothingElse) {
    on_request_ = [failed = std::make_shared<std::atomic<bool>>(false)](std::string_view method,
                                                                        const std::stop_token&) {
        if (method == publish && !failed->exchange(true)) {
            throw std::runtime_error("the disk gave up");
        }
    };
    start();
    const auto u = uri("pkg/broken.py");
    open(u, "x = (1\n", "python");
    EXPECT_EQ(codes(u, 1), syntax);
    notify("textDocument/didChange", change(u, 2, "y = (2\n"));
    EXPECT_EQ(codes(u, 2), syntax);
}

#if !defined(_WIN32)
// An `ulsp.toml` nobody may read: as with a broken one, what is not checked is said.
TEST_F(LspDiagnostics, AnUnreadableConfigIsSaidAndDiagnosticsGoOn) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root reads every file";
    }
    spit(repo() / "ulsp.toml", "[layers.util]\npaths = [\"src/log.ts\"]\n");
    start();
    settle_index();
    fs::permissions(repo() / "ulsp.toml", fs::perms::none);
    const auto u = uri("src/log.ts");
    const std::string text = slurp(repo() / "src/log.ts");
    open(u, text, "typescript");
    EXPECT_EQ(codes(u, 1), std::vector<std::string>{"layer-config"});
    fs::permissions(repo() / "ulsp.toml", fs::perms::owner_all);
    notify("textDocument/didChange", change(u, 2, text));
    EXPECT_EQ(codes(u, 2), std::vector<std::string>{});
}
#endif

TEST_F(LspDiagnostics, NoneOfAClosedDocumentFollowTheEmptyListOfItsClose) {
    const auto computing = std::make_shared<Gate>();
    on_request_ = [computing](std::string_view method, const std::stop_token&) {
        if (method == publish) {
            computing->enter();
        }
    };
    start();
    const Opener on_the_way_out(computing);
    const auto u = uri("pkg/broken.py");
    open(u, "x = (1\n", "python");
    (void)request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + u + R"("}})");
    clock_.advance(std::chrono::milliseconds{150});
    ASSERT_TRUE(computing->holds(1, wait_limit));
    notify("textDocument/didClose", R"({"textDocument":{"uri":")" + u + R"("}})");
    (void)log_.wait(
        [&](const rpc::JsonValue& m) {
            return m.field("method").present() && m.require("method").as_string() == publish &&
                   !m.require("params").field("version").present();
        },
        "the empty list of the close");
    // Opened again before the first one's are known, with nothing wrong in it.
    open(u, "x = 1\n", "python");
    computing->open();
    EXPECT_EQ(codes(u, 1), std::vector<std::string>{}) << "of the text that was closed";
}

// The session that ends joins the thread: a large file would be typed to its end first.
TEST(LspTypeDiagnostics, AreGivenUpWhenTheSessionEnds) {
    lsp::detail::Documents documents(
        [](const std::optional<std::filesystem::path>&) {
            return lsp::detail::Languages(std::shared_ptr<void>(),
                                          &analysis::parse::LanguageRegistry::builtin());
        },
        [](const std::filesystem::path&) { return std::string(); });
    const auto view = documents.open("untitled:a", "typescript", 1, "const a: number = 1;\n");
    std::stop_source stop;
    EXPECT_NO_THROW((void)lsp::detail::type_diagnostics(*view, stop.get_token()));
    stop.request_stop();
    EXPECT_THROW((void)lsp::detail::type_diagnostics(*view, stop.get_token()), core::Cancelled);
}

} // namespace
} // namespace ulsp::test
