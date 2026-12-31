// A name, or a handle, that more than one symbol has. A question about one symbol is
// answered for none of them: it lists them with their handles, for an answer about the
// best ranked one reads as the answer about the one that was meant. `impact` is about a
// set and starts from every one.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& answer, std::string_view text) {
    return answer.text.find(text) != std::string::npos;
}

/// The handle on the first line of `text` that has `place`.
std::string handle_of(const std::string& text, std::string_view place) {
    const auto at = text.find('#', text.find(place));
    return at == std::string::npos
               ? std::string()
               : text.substr(at, text.find_first_not_of("0123456789abcdef", at + 1) - at);
}

class EngineMcpNaming : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "pkg/pools.py", "class Store:\n    def drain(self):\n        return 1\n\n\n"
                                      "class Queue:\n    def drain(self):\n        return 2\n\n\n"
                                      "def one():\n    return Store().drain()\n\n\n"
                                      "def two():\n    return Queue().drain()\n");
        // Two whose hashes begin with the same six digits, #808dea, found by trying names.
        spit(repo() / "m.py", "def f3505():\n    return 1\n\n\ndef f3927():\n    return 2\n\n\n"
                              "def calls_one():\n    return f3505()\n\n\n"
                              "def calls_other():\n    return f3927()\n");
        // Here and not in its test: the first C++ file loads the language, which takes
        // longer than a call may under a sanitizer.
        spit(repo() / "native/put.cpp", "int sink(int a) {\n    return a;\n}\n\n"
                                        "int put(int a) {\n    return a;\n}\n\n"
                                        "int put(int a, int b) {\n    return sink(a + b);\n}\n\n"
                                        "int put(int a, int b, int c) {\n    return a;\n}\n\n"
                                        "int caller() {\n    return put(1, 2);\n}\n");
        start();
    }
};

TEST_F(EngineMcpNaming, AQuestionAboutOneSymbolIsAnsweredForNoneOfSeveral) {
    const std::string store = handle_of(call("search", R"({"query":"Store.drain"})").text, ":2");
    ASSERT_GE(store.size(), 7U);
    for (const auto& [tool, before, after] :
         std::vector<std::tuple<std::string, std::string, std::string>>{
             {"symbol", R"({"handle":)", "}"},
             {"relations", R"({"handle":)", "}"},
             {"path", R"({"to":"one","from":)", "}"},
             {"path", R"({"from":"one","to":)", "}"},
             {"rename", R"({"new_name":"empty","handle":)", "}"},
             {"edit_symbol", R"({"op":"delete","handle":)", "}"},
         }) {
        SCOPED_TRACE(tool + before);
        const auto several = call(tool, before + "\"drain\"" + after);
        EXPECT_FALSE(several.is_error) << several.text;
        EXPECT_TRUE(has(several, "status: refused\nsummary: \"drain\" names 2 symbols"))
            << several.text;
        EXPECT_TRUE(has(several, "- method Store.drain (pkg/pools.py:2) #")) << several.text;
        EXPECT_TRUE(has(several, "- method Queue.drain (pkg/pools.py:7) #")) << several.text;
        const auto next = several.next();
        ASSERT_EQ(next.size(), 2U) << several.text;
        for (const auto& one : next) {
            EXPECT_EQ(one.tool, tool);
            const auto followed = call(one.tool, one.arguments);
            EXPECT_FALSE(has(followed, "names 2 symbols")) << followed.text;
        }
        const auto one = call(tool, before + '"' + store + '"' + after);
        EXPECT_FALSE(has(one, "names 2 symbols")) << one.text;
    }
}

// A question about `flush` means the program's, and the answer opens with what it is not about.
// What writes asks all the same.
TEST_F(EngineMcpNaming, ATestsHelperOfTheNameIsPassedOverAndNamedAndNeverForAWrite) {
    write_file("pkg/flushing.py", "from pkg.pools import one\n\n\n"
                                  "def flush():\n    return one()\n\n\n"
                                  "def calls_flush():\n    return flush()\n");
    write_file("tests/fakes.py", "def flush():\n    return None\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"symbol", R"({"handle":"flush"})"},
             {"relations", R"({"handle":"flush"})"},
             {"path", R"({"from":"flush","to":"one"})"},
             {"path", R"({"from":"calls_flush","to":"flush"})"}}) {
        const auto answer = call(tool, arguments);
        EXPECT_FALSE(has(answer, "status: refused")) << answer.text;
        EXPECT_TRUE(has(answer, "\n\"flush\" names 2 symbols; this is about the only one outside "
                                "tests, and not about:\n- function flush (tests/fakes.py:1) #"))
            << answer.text;
        EXPECT_TRUE(has(answer, "function flush (pkg/flushing.py:4")) << answer.text;
    }
    const std::string before = slurp(repo() / "pkg/flushing.py");
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"rename", R"({"handle":"flush","new_name":"empty","apply":true})"},
             {"edit_symbol", R"({"handle":"flush","op":"delete","apply":true})"}}) {
        const auto refused = call(tool, arguments);
        EXPECT_TRUE(has(refused, "status: refused\nsummary: \"flush\" names 2 symbols"))
            << refused.text;
    }
    EXPECT_EQ(slurp(repo() / "pkg/flushing.py"), before);
}

TEST_F(EngineMcpNaming, NothingIsWrittenForANameTwoSymbolsHave) {
    const std::string pools = slurp(repo() / "pkg/pools.py");
    for (const auto& [tool, arguments] : std::vector<std::pair<std::string, std::string>>{
             {"rename", R"({"handle":"drain","new_name":"empty","apply":true})"},
             {"edit_symbol", R"({"handle":"drain","op":"delete","apply":true})"}}) {
        const auto refused = call(tool, arguments);
        EXPECT_TRUE(has(refused, "status: refused")) << refused.text;
        for (const auto& next : refused.next()) {
            EXPECT_EQ(next.arguments.find("apply"), std::string::npos) << next.arguments;
            static_cast<void>(call(next.tool, next.arguments));
        }
    }
    EXPECT_EQ(slurp(repo() / "pkg/pools.py"), pools);
}

TEST_F(EngineMcpNaming, ImpactStartsFromEverySymbolOfTheNameAndSaysSo) {
    const auto both = call("impact", R"({"handles":["drain"]})");
    EXPECT_TRUE(has(both, "\"drain\" names 2 symbols: every one is taken as changed")) << both.text;
    EXPECT_TRUE(has(both, "changed (2):")) << both.text;
    EXPECT_TRUE(has(both, "function one (pkg/pools.py:11)")) << both.text;
    EXPECT_TRUE(has(both, "function two (pkg/pools.py:15)")) << both.text;
    const auto one = call("impact", R"({"handles":["Queue.drain"]})");
    EXPECT_FALSE(has(one, "taken as changed")) << one.text;
    EXPECT_FALSE(has(one, "function one (pkg/pools.py:11)")) << one.text;
}

// "No path" was said of the first overload, while another one had it.
TEST_F(EngineMcpNaming, APathMayStartAndEndAtAnyOverload) {
    const auto from = call("path", R"({"from":"put","to":"sink","allow_heuristic":true})");
    EXPECT_TRUE(has(from, "summary: 1 hops from put to sink")) << from.text;
    EXPECT_TRUE(has(from, "function put (native/put.cpp:9)")) << from.text;
    const auto to = call("path", R"({"from":"caller","to":"put","allow_heuristic":true})");
    EXPECT_TRUE(has(to, "summary: 1 hops from caller to put")) << to.text;
}

TEST_F(EngineMcpNaming, AHandleOnALineIsOfThatSymbolAndOfNoOther) {
    const auto found = call("search", R"({"query":"f3505"})");
    const std::string first = handle_of(found.text, "f3505 m.py:1");
    const std::string second =
        handle_of(call("search", R"({"query":"f3927"})").text, "f3927 m.py:5");
    ASSERT_NE(first, second);
    for (const auto& handle : {first, second}) {
        EXPECT_GT(handle.size(), 7U) << handle;
        EXPECT_TRUE(handle.starts_with("#808dea")) << handle;
    }
    const auto callers = call("relations", R"({"handle":")" + second + R"("})");
    EXPECT_TRUE(has(callers, "subject: function f3927 (m.py:5) " + second)) << callers.text;
    EXPECT_TRUE(has(callers, "calls_other")) << callers.text;
    EXPECT_FALSE(has(callers, "calls_one")) << callers.text;

    // Six digits, from before the other one was written: it says it names both now.
    const auto old = call("relations", R"({"handle":"#808dea"})");
    EXPECT_TRUE(has(old, "status: refused\nsummary: \"#808dea\" names 2 symbols")) << old.text;
    EXPECT_TRUE(has(old, first + ", used 1 time\n")) << old.text;
    EXPECT_TRUE(has(old, second + ", used 1 time\n")) << old.text;

    // An edit by the longer one lands in its symbol.
    const auto edited =
        call("edit_symbol", R"({"handle":")" + second +
                                R"(","op":"replace_body","text":"def f3927():\n    return 3",)" +
                                R"("apply":true})");
    EXPECT_TRUE(has(edited, "status: applied")) << edited.text;
    const auto text = slurp(repo() / "m.py");
    EXPECT_NE(text.find("def f3505():\n    return 1\n"), std::string::npos) << text;
    EXPECT_NE(text.find("def f3927():\n    return 3\n"), std::string::npos) << text;
}

// A name as it is copied has its call's brackets behind it. Those of `operator()` are its name.
TEST_F(EngineMcpNaming, TheBracketsOfAnOperatorAreItsName) {
    spit(repo() / "native/till.hpp", "struct Till {\n"
                                     "  int operator[](int i) const { return i; }\n"
                                     "  int operator()(int i) const { return i; }\n"
                                     "  Till operator,(const Till& o) const { return o; }\n"
                                     "  int look() const { return 1; }\n};\n");
    events_->add(repo(), "native/till.hpp");
    for (const auto& [spec, line] :
         std::vector<std::pair<std::string, std::string>>{{"Till::operator()", "3"},
                                                          {"`Till::operator()`", "3"},
                                                          {"operator()(int)", "3"},
                                                          {"Till::operator[](int)", "2"},
                                                          {"operator,(const Till&)", "4"},
                                                          {"`Till::look()`", "5"}}) {
        const auto r = call("symbol", R"({"handle":")" + spec + "\"}");
        EXPECT_TRUE(has(r, "status: ok\n")) << spec << "\n" << r.text;
        EXPECT_TRUE(has(r, "(native/till.hpp:" + line + "-")) << spec << "\n" << r.text;
    }
}

class EngineMcpMarkedName : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "lib/till.rb", ruby_);
        spit(repo() / "lib/desk.ex", "defmodule Desk do\n  def shut!(n), do: n\n"
                                     "  def go, do: Enum.map([shut!(1)], &shut!/1)\nend\n");
        start();
    }

    std::string rename(const std::string& handle, const std::string& name) {
        return call("rename",
                    R"({"handle":")" + handle + R"(","new_name":")" + name + R"(","apply":true})")
            .text;
    }

    std::string ruby_ = "class Till\n  def open?\n    true\n  end\n\n  def low?\n    !open?\n"
                        "  end\n\n  def go\n    open? ? 1 : 2\n  end\nend\n\nTill.new.open?\n";
};

// `open?` of Ruby and `shut!` of Elixir could be renamed to anything but what they are like.
TEST_F(EngineMcpMarkedName, TakesAnotherWithAMark) {
    const auto ruby = rename("Till#open?", "free?");
    EXPECT_TRUE(ruby.starts_with("status: applied\n")) << ruby;
    EXPECT_EQ(slurp(repo() / "lib/till.rb"),
              "class Till\n  def free?\n    true\n  end\n\n  def low?\n    !free?\n  end\n\n"
              "  def go\n    free? ? 1 : 2\n  end\nend\n\nTill.new.free?\n");
    const auto elixir = rename("Desk.shut!", "close!");
    EXPECT_TRUE(elixir.starts_with("status: applied\n")) << elixir;
    EXPECT_EQ(slurp(repo() / "lib/desk.ex"),
              "defmodule Desk do\n  def close!(n), do: n\n"
              "  def go, do: Enum.map([close!(1)], &close!/1)\nend\n");
}

TEST_F(EngineMcpMarkedName, IsNoneThatIsTakenOrNoName) {
    const auto taken = rename("Till#open?", "low?");
    EXPECT_TRUE(taken.starts_with("status: refused\n")) << taken;
    for (const auto& [handle, name] :
         std::vector<std::pair<std::string, std::string>>{{"Till#open?", "?"},
                                                          {"Till#open?", "free??"},
                                                          {"Till#open?", "fr?ee"},
                                                          {"Till#open?", "1?"},
                                                          {"Till", "Desk?"}}) {
        const auto told = rename(handle, name);
        EXPECT_NE(told.find("is not a new identifier"), std::string::npos) << name << "\n" << told;
    }
    EXPECT_EQ(slurp(repo() / "lib/till.rb"), ruby_);
}

} // namespace
