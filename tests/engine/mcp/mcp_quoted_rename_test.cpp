// A rename of a class writes it in the types that Python has in quotes too, and one of a method
// takes a call on a `"A | N"` for what it is: a guess.
#include "mcp_fixture.hpp"

#include <string>

namespace ulsp::test {
namespace {

class EngineMcpQuotedRename : public McpFixture {
protected:
    std::string renamed(const std::string& handle, const std::string& now) {
        return call("rename",
                    R"({"handle":")" + handle + R"(","new_name":")" + now + R"(","apply":true})")
            .text;
    }
};

TEST_F(EngineMcpQuotedRename, WritesEachTypeInQuotes) {
    spit(repo() / "a.py", "class Till:\n    pass\n");
    spit(repo() / "main.py",
         "from typing import Optional\n\nimport a\nfrom a import Till\n\n\n"
         "def f(x: \"Till\", y: \"Optional[Till]\", z: \"Till | None\") -> \"list[Till]\": ...\n"
         "def g(x: \"a.Till\", y: 'list[\"Till\"]', z: \"\"\"Till\"\"\"): ...\n");
    start();
    const auto text = renamed("a.py:Till", "Desk");
    EXPECT_TRUE(text.starts_with("status: applied\n")) << text;
    EXPECT_EQ(
        slurp(repo() / "main.py"),
        "from typing import Optional\n\nimport a\nfrom a import Desk\n\n\n"
        "def f(x: \"Desk\", y: \"Optional[Desk]\", z: \"Desk | None\") -> \"list[Desk]\": ...\n"
        "def g(x: \"a.Desk\", y: 'list[\"Desk\"]', z: \"\"\"Desk\"\"\"): ...\n");
}

TEST_F(EngineMcpQuotedRename, TellsOfATypeInAnAliasThatIsNotProven) {
    spit(repo() / "a.py", "class Till:\n    pass\n");
    spit(repo() / "b.py", "if FAST:\n    class Till:\n        pass\n");
    spit(repo() / "main.py", "from a import *\nfrom b import *\n\ntype Alias = list[\"Till\"]\n"
                             "type Word = \"Till\"\nx: list[\"Till\"] = []\n");
    start();
    const auto text = renamed("a.py:Till", "Desk");
    EXPECT_TRUE(text.starts_with("status: refused\n")) << text;
    EXPECT_NE(text.find("is not proven (2):\n- main.py:4  type Alias = list[\"Till\"]\n"
                        "- main.py:6  x: list[\"Till\"] = []\n"),
              std::string::npos)
        << text;
}

/// `L["Till"]` is a text that a program compares, whatever class has the name.
TEST_F(EngineMcpQuotedRename, WritesNoLiteralByAnotherName) {
    spit(repo() / "a.py", "class Till:\n    pass\n");
    const std::string use = "from typing import Literal as L\n\nfrom a import Till\n\n\n"
                            "def f(x: L[\"Till\", \"Desk\"], y: \"Till\"): ...\n";
    spit(repo() / "main.py", use);
    start();
    const auto text = renamed("a.py:Till", "Box");
    EXPECT_TRUE(text.starts_with("status: applied\n")) << text;
    EXPECT_EQ(slurp(repo() / "main.py"),
              "from typing import Literal as L\n\nfrom a import Box\n\n\n"
              "def f(x: L[\"Till\", \"Desk\"], y: \"Box\"): ...\n");
}

TEST_F(EngineMcpQuotedRename, LeavesACallOnOneOfTwo) {
    const std::string main = "class A:\n    def load(self):\n        return 1\n\n\n"
                             "class N:\n    def load(self):\n        return 3\n\n\n"
                             "def go(d: \"A | N\"):\n    if isinstance(d, A):\n"
                             "        return 5\n    return d.load()\n";
    spit(repo() / "main.py", main);
    start();
    const auto text = renamed("A.load", "fetch");
    EXPECT_TRUE(text.starts_with("status: refused\n")) << text;
    EXPECT_NE(text.find("is not proven (1):\n- main.py:14  return d.load()\n"), std::string::npos)
        << text;
    EXPECT_EQ(slurp(repo() / "main.py"), main);
}

} // namespace
} // namespace ulsp::test
