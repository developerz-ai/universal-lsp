// Two calls that write the same files at once, of one session or of two: one writes at a time, and
// the other plans on what that left. Each planned on the same text before, and the slower one
// stopped half way: a definition with its new name, and its users without.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::test::Harness;
using ulsp::test::slurp;
using ulsp::test::spit;

constexpr int kUsers = 12;
const std::string kLoad = R"({"handle":"desk/till.py:load","new_name":"fetch","apply":true})";
const std::string kSave = R"({"handle":"desk/safe.py:save","new_name":"store","apply":true})";

class EngineMcpWriteTurns : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "desk/till.py", "def load(x):\n    return x + 1\n");
        spit(repo() / "desk/safe.py", "def save(x):\n    return x + 2\n");
        for (int i = 0; i < kUsers; ++i) {
            spit(user(i), "from desk.till import load\nfrom desk.safe import save\n\n"
                          "print(load(3), save(4))\n");
        }
        start();
    }

    fs::path user(int i) const { return repo() / ("desk/user" + std::to_string(i) + ".py"); }

    /// `first` of this session, and `second` of `theirs` once the first is under way: it takes in
    /// what is new on the disk, and is held there until both are sent.
    std::vector<std::string> at_once(const std::string& first, Harness& theirs, std::size_t& sent,
                                     const std::string& second) {
        spit(repo() / "desk/new.py", "x = 1\n");
        extracting_.close();
        const auto one = ++sent_;
        send(harness_, one, first);
        EXPECT_TRUE(extracting_.holds());
        const auto two = ++sent;
        send(theirs, two, second);
        extracting_.open();
        return {text_of(harness_.out.message(one)), text_of(theirs.out.message(two))};
    }

    static void send(Harness& to, std::size_t id, const std::string& params) {
        to.send(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) +
                R"(,"method":"tools/call","params":)" + params + "}");
    }

    static std::string rename(const std::string& arguments) {
        return R"({"name":"rename","arguments":)" + arguments + "}";
    }

    static std::string text_of(const std::string& response) {
        const auto doc = ulsp::rpc::JsonDoc::parse(response);
        const auto result = doc.root().field("result");
        return result.present()
                   ? std::string(
                         result.require("content").elements().at(0).require("text").as_string())
                   : response;
    }

    void expect_both(const std::vector<std::string>& answers) const {
        for (const auto& text : answers) {
            EXPECT_TRUE(text.starts_with("status: applied\n")) << text;
        }
        EXPECT_EQ(slurp(repo() / "desk/till.py"), "def fetch(x):\n    return x + 1\n");
        EXPECT_EQ(slurp(repo() / "desk/safe.py"), "def store(x):\n    return x + 2\n");
        for (int i = 0; i < kUsers; ++i) {
            EXPECT_EQ(slurp(user(i)), "from desk.till import fetch\nfrom desk.safe import store\n\n"
                                      "print(fetch(3), store(4))\n");
        }
    }
};

TEST_F(EngineMcpWriteTurns, TwoRenamesOfOneSession) {
    expect_both(at_once(rename(kLoad), harness_, sent_, rename(kSave)));
}

TEST_F(EngineMcpWriteTurns, TwoRenamesOfTwoSessions) {
    Harness theirs{ulsp::rpc::Protocol::mcp};
    ulsp::session::Session session(*registry_, repo(), process_);
    const ulsp::mcp::McpServer server(
        theirs.dispatcher,
        ulsp::mcp::code_tools(session, harness_.clock, ulsp::mcp::CodeToolsOptions{call_deadline}));
    theirs.send(R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{)"
                R"("protocolVersion":"2025-06-18","capabilities":{}}})");
    theirs.send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    theirs.out.wait_for(1);
    std::size_t sent = 1;
    expect_both(at_once(rename(kLoad), theirs, sent, rename(kSave)));
}

// The rename finds the use that the edit has just written.
TEST_F(EngineMcpWriteTurns, AnEditAndARename) {
    const auto answers =
        at_once(R"({"name":"edit_symbol","arguments":{"handle":"desk/safe.py:save",)"
                R"j("op":"insert_after","text":"\n\ndef twice(x):\n    return save(save(x))",)j"
                R"("apply":true}})",
                harness_, sent_, rename(kSave));
    for (const auto& text : answers) {
        EXPECT_TRUE(text.starts_with("status: applied\n")) << text;
    }
    EXPECT_EQ(slurp(repo() / "desk/safe.py"),
              "def store(x):\n    return x + 2\n\n\ndef twice(x):\n    return store(store(x))\n");
}

class EngineMcpWriteTurnInVain : public ulsp::test::McpFixture {};

// It has written nothing, and says so: the caller asks again.
TEST_F(EngineMcpWriteTurnInVain, SaysThatOthersWrite) {
    start(true, std::chrono::milliseconds{50});
    const auto store = slurp(repo() / "pkg/store.py");
    const auto turn = session_->workspace("").writers().try_take();
    ASSERT_TRUE(turn);
    const auto r =
        call("rename", R"({"handle":"open_store","new_name":"make_store","apply":true})");
    EXPECT_TRUE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("other calls are writing to the workspace"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("retry_after: "), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "pkg/store.py"), store);
}

} // namespace
