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

/// A folder whose first load is held at its first file, with a rule `src/log.ts` breaks.
class LspFirstLoad : public LspDiagnostics {
protected:
    void SetUp() override {
        spit(repo() / "ulsp.toml", "[layers.app]\npaths = [\"src/main.ts\"]\nmay_use = [\"util\"]\n"
                                   "[layers.util]\npaths = [\"src/log.ts\"]\n");
        extract_fault_ = [held = held_](const std::string&) { held->enter(); };
        start();
        ASSERT_TRUE(held_->holds(1, wait_limit));
    }

    void TearDown() override { held_->open(); }

    /// Layer warnings for `doc_uri` at `version`.
    static std::function<bool(const rpc::JsonValue&)> with_layers(const std::string& doc_uri,
                                                                  std::int64_t version) {
        return [of = diagnostics_of(doc_uri, version)](const rpc::JsonValue& m) {
            if (!of(m)) {
                return false;
            }
            const auto items = m.require("params").require("diagnostics").elements();
            return !items.empty() && items[0].require("code").as_string() == "layer";
        };
    }

    std::size_t published_times(const std::string& doc_uri, std::int64_t version) {
        std::size_t n = 0;
        (void)log_.has([&, of = diagnostics_of(doc_uri, version)](const rpc::JsonValue& m) {
            n += of(m) ? 1U : 0U;
            return false;
        });
        return n;
    }

    std::shared_ptr<Gate> held_ = std::make_shared<Gate>();
    const std::string log_ts_ = uri("src/log.ts");
};

// What the index has to add follows once it is there, without an edit or a question; a
// document it has nothing to add to is not published again.
TEST_F(LspFirstLoad, WhatTheIndexAddsFollowsWhenItIsDone) {
    const auto broken = uri("pkg/broken.py"); // published before src/log.ts, whichever time
    open(broken, "x = (1\n", "python");
    EXPECT_EQ(codes(broken, 1), syntax);
    open(log_ts_, slurp(repo() / "src/log.ts"), "typescript");
    EXPECT_EQ(codes(log_ts_, 1), std::vector<std::string>{});
    held_->open();
    (void)log_.wait(with_layers(log_ts_, 1), "the layer warnings after the load");
    EXPECT_EQ(published_times(log_ts_, 1), 2U);
    EXPECT_EQ(published_times(broken, 1), 1U) << "the index had nothing to add";
}

// Only the text of now: a version edited since is told with what it says itself.
TEST_F(LspFirstLoad, AnOlderVersionIsNotPublishedAgain) {
    const std::string text = slurp(repo() / "src/log.ts");
    open(log_ts_, text, "typescript");
    EXPECT_EQ(codes(log_ts_, 1), std::vector<std::string>{});
    notify("textDocument/didChange", change(log_ts_, 2, text));
    held_->open();
    settle_index();
    clock_.advance(std::chrono::milliseconds{150});
    (void)log_.wait(with_layers(log_ts_, 2), "the layer warnings of the edit");
    EXPECT_EQ(published_times(log_ts_, 1), 1U);
}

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

// A change that could not be applied: what is found by then is of a text that the editor has not.
TEST_F(LspDiagnostics, NoneOfATextThatWasLostFollowTheChangeThatLostIt) {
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
    notify("textDocument/didChange",
           R"({"textDocument":{"uri":")" + u + R"(","version":null},"contentChanges":[]})");
    // On its lane: the change was refused when this is answered.
    (void)request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + u + R"("}})");
    open(u, "x = 1\n", "python", 2);
    computing->open();
    EXPECT_EQ(codes(u, 2), std::vector<std::string>{});
    EXPECT_FALSE(log_.has(diagnostics_of(u, 1))) << "of the text that was lost";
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
