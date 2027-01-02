// The way past a new name that something else has: the line of that in `keep`, wherever it is. And
// where that is no way, for nobody was told of all that is in it. And that all is told of whichever
// part of the symbol is asked about.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace ulsp::test {
namespace {

class EngineMcpTakenKept : public McpFixture {};

// The line of what has the name, wherever that is, says that it is meant.
TEST_F(EngineMcpTakenKept, IsWrittenWhereTheCallerNamesIt) {
    spit(repo() / "p.kt", "open class P {\n    fun fetch() = 7\n}\n");
    spit(repo() / "a.kt", "fun load() = 1\n");
    spit(repo() / "in.kt", "class In : P() {\n    fun go() = load()\n}\n");
    start();
    const auto done = call("rename", R"({"handle":"a.kt:load","new_name":"fetch","apply":true,)"
                                     R"("keep":["p.kt:2"]})")
                          .text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find("`fetch` is something else there too, as keep says that it may be (1):\n"
                        "- p.kt:2  method P.fetch\n"),
              std::string::npos)
        << done;
    EXPECT_EQ(slurp(repo() / "in.kt"), "class In : P() {\n    fun go() = fetch()\n}\n");
}

// Of more uses than an answer lists nobody can say that all are meant.
TEST_F(EngineMcpTakenKept, IsNotWrittenPastWhatNobodyWasToldOf) {
    std::string uses;
    std::string keep;
    for (int i = 1; i <= 60; ++i) {
        uses += "puts " + std::to_string(i) + "\n";
        keep += (keep.empty() ? "\"b.rb:" : ",\"b.rb:") + std::to_string(i) + '"';
    }
    uses += "puts 61\n";
    spit(repo() / "a.rb", "def load_all(x)\n  x\nend\n");
    spit(repo() / "b.rb", uses);
    start();
    const auto done =
        call("rename",
             R"({"handle":"a.rb:load_all","new_name":"puts","apply":true,"keep":[)" + keep + "]}")
            .text;
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("`puts` is something else at more places than an answer lists"),
              std::string::npos)
        << done;
    EXPECT_EQ(slurp(repo() / "a.rb"), "def load_all(x)\n  x\nend\n");
}

// A file that has the word and no use of it is none of those.
TEST_F(EngineMcpTakenKept, IsWrittenPastAllThatWasToldWhereALaterFileHasTheWordAlone) {
    std::string uses;
    std::string keep;
    for (int i = 1; i <= 60; ++i) {
        uses += "puts " + std::to_string(i) + "\n";
        keep += (keep.empty() ? "\"b.rb:" : ",\"b.rb:") + std::to_string(i) + '"';
    }
    spit(repo() / "a.rb", "def load_all(x)\n  x\nend\n");
    spit(repo() / "b.rb", uses);
    spit(repo() / "c.rb", "def go(puts)\n  puts + 1\nend\n");
    start();
    const std::string ask = R"({"handle":"a.rb:load_all","new_name":"puts","apply":true)";
    const auto told = call("rename", ask + "}").text;
    EXPECT_TRUE(told.starts_with("status: refused\n")) << told;
    EXPECT_EQ(told.find("more places than an answer lists"), std::string::npos) << told;
    const auto done = call("rename", ask + R"(,"keep":[)" + keep + "]}").text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
}

TEST_F(EngineMcpTakenKept, IsNotWrittenPastALaterFileThatNobodyWasToldOf) {
    std::string uses;
    std::string keep;
    for (int i = 1; i <= 60; ++i) {
        uses += "puts " + std::to_string(i) + "\n";
        keep += (keep.empty() ? "\"b.rb:" : ",\"b.rb:") + std::to_string(i) + '"';
    }
    spit(repo() / "a.rb", "def load_all(x)\n  x\nend\n");
    spit(repo() / "b.rb", uses);
    spit(repo() / "c.rb", "puts 61\n");
    start();
    const auto done =
        call("rename",
             R"({"handle":"a.rb:load_all","new_name":"puts","apply":true,"keep":[)" + keep + "]}")
            .text;
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("more places than an answer lists"), std::string::npos) << done;
}

// `require Shop` takes no function of it, so `abs(1)` most likely stays what it is, however many of
// those there are.
TEST_F(EngineMcpTakenKept, IsWrittenPastAnyNumberThatMayStandBesideIt) {
    std::string use = "defmodule Use do\n  require Shop\n\n  def go do\n";
    for (int i = 0; i < 61; ++i) {
        use += "    abs(" + std::to_string(i) + ")\n";
    }
    spit(repo() / "shop.ex", "defmodule Shop do\n  def load(x), do: x\nend\n");
    spit(repo() / "use.ex", use + "  end\nend\n");
    start();
    const auto done =
        call("rename", R"({"handle":"Shop.load","new_name":"abs","apply":true})").text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find("and may stand beside it at more places than an answer lists"),
              std::string::npos)
        << done;
}

// One place is one, however often it is meant.
TEST_F(EngineMcpTakenKept, IsWrittenPastOnePlaceThatIsUsedOften) {
    std::string own = "export function fetch(x: number) { return x; }\n"
                      "export function go() {\n  function load(x: number) { return x; }\n"
                      "  let sum = load(1);\n";
    for (int i = 0; i < 61; ++i) {
        own += "  sum += fetch(2);\n";
    }
    spit(repo() / "a.ts", own + "  return sum;\n}\n");
    start();
    const auto done = call("rename", R"({"handle":"a.ts:load","new_name":"fetch","apply":true,)"
                                     R"("keep":["a.ts:1"]})")
                          .text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(done.find("more places than an answer lists"), std::string::npos) << done;
}

// A file that nobody could read is passed by whoever has looked at it.
TEST_F(EngineMcpTakenKept, IsWrittenPastAFileThatWasNotReadWhereKeepListsIt) {
    spit(repo() / "a.rb", "def load_all(x)\n  x\nend\n");
    spit(repo() / "b.rb", "puts 1\n");
    start();
    spit(repo() / "b.rb", "puts 1, 2\n"); // and nobody told of it
    const std::string ask = R"({"handle":"a.rb:load_all","new_name":"puts")";
    const auto shown = call("rename", ask + "}").text;
    EXPECT_NE(shown.find("1 file not read for a `puts` of its own, so apply is refused"),
              std::string::npos)
        << shown;
    EXPECT_NE(shown.find("since it changed (1 file):\n- b.rb\n"), std::string::npos) << shown;
    const auto kept = call("rename", ask + R"(,"keep":["b.rb"]})").text;
    EXPECT_TRUE(kept.starts_with("status: preview\n")) << kept;
    EXPECT_EQ(kept.find("apply is refused"), std::string::npos) << kept;
}

class EngineMcpTakenByAnOverload : public McpFixture {};

// The overload that `fetch("a")` runs from then on was listed in the words of the one that it never
// runs, and whoever read them had to find out which was which.
TEST_F(EngineMcpTakenByAnOverload, SaysWhichOfThemACallMayRun) {
    spit(repo() / "quay/Till.java", "package quay;\nclass Till {\n"
                                    "  int load(Object a) { return 1; }\n"
                                    "  int fetch(String a) { return 2; }\n"
                                    "  int stow(String a, int b) { return 3; }\n"
                                    "  int go() { return load(\"a\"); }\n}\n");
    spit(repo() / "dock/Base.java", "package dock;\nclass Base {\n"
                                    "  int fetch(String a) { return 2; }\n"
                                    "  int stow(String a, int b) { return 3; }\n}\n");
    spit(repo() / "dock/Desk.java", "package dock;\nclass Desk extends Base {\n"
                                    "  int load(Object a) { return 1; }\n"
                                    "  int go() { return load(\"a\"); }\n}\n");
    spit(repo() / "hold/src/lib.rs", "pub trait Load {\n    fn load(&self) -> i32;\n}\n"
                                     "pub struct Till;\nimpl Load for Till {\n"
                                     "    fn load(&self) -> i32 {\n        1\n    }\n}\n"
                                     "impl Till {\n    pub fn fetch(&self) -> i32 {\n"
                                     "        2\n    }\n}\n"
                                     "pub fn go(till: Till) -> i32 {\n    till.load()\n}\n");
    start();
    const std::string may = "takes as many arguments, so a call may run the other of the two from "
                            "then on: ";
    const std::string never = "takes another number of arguments, so no call changes: ";
    const std::string first =
        "what a type has itself wins over what a trait gives it, so a call on "
        "a value may run the other of the two from then on: ";

    struct Case {
        std::string handle;
        std::string to;
        std::string said;
        bool read; // whoever renames has something to look at
    };

    for (const auto& c :
         {Case{"quay/Till.java:Till.load", "fetch", may + "quay/Till.java:4\n", true},
          Case{"quay/Till.java:Till.load", "stow", never + "quay/Till.java:5\n", false},
          Case{"dock/Desk.java:Desk.load", "fetch", may + "dock/Base.java:3\n", true},
          Case{"dock/Desk.java:Desk.load", "stow", never + "dock/Base.java:4\n", false},
          Case{"hold/src/lib.rs:Till.load", "fetch", first + "hold/src/lib.rs:11\n", true}}) {
        const auto r =
            call("rename", R"({"handle":")" + c.handle + R"(","new_name":")" + c.to + "\"}").text;
        EXPECT_NE(r.find("and may stand beside it (1):\n"), std::string::npos) << r;
        EXPECT_NE(r.find("\n" + c.said), std::string::npos) << c.said << " in\n" << r;
        EXPECT_EQ(r.find("\nfix: read those: ") != std::string::npos, c.read) << r;
    }
}

class EngineMcpTakenByAClause : public McpFixture {};

// The head alone says that `load/2` is `load/1` too, and takes what `length([1])` passes.
TEST_F(EngineMcpTakenByAClause, OfElixirIsToldAsOfItsHead) {
    const std::string text = "defmodule Till do\n  def load(x, y \\\\ 1)\n  def load(0, y), do: y\n"
                             "  def load(x, y), do: x + y\n"
                             "  def go(n), do: load(n, 1) + length([1])\nend\n";
    spit(repo() / "a.ex", text);
    start();
    const auto found = call("search", R"({"query":"load"})").text;
    for (const std::string line : {"a.ex:2", "a.ex:4"}) {
        const auto at = found.rfind('#', found.find(line + "  "));
        ASSERT_NE(at, std::string::npos) << found;
        const auto done = call("rename", R"({"handle":")" + found.substr(at, 7) +
                                             R"(","new_name":"length","apply":true})")
                              .text;
        EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
        EXPECT_NE(done.find("`length` is something else there too, and one of them hides the other "
                            "(1):\n- a.ex:5  def go(n), do: load(n, 1) + length([1])\n"),
                  std::string::npos)
            << line << "\n"
            << done;
        EXPECT_EQ(slurp(repo() / "a.ex"), text);
    }
}

} // namespace
} // namespace ulsp::test
