// The way past a new name that something else has: the line of that in `keep`, wherever it is. And
// where that is no way, for nobody was told of all that is in it.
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

} // namespace
} // namespace ulsp::test
