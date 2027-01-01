// A method of a class that hundreds are built on: what else it may run instead of is looked for
// through all of them, and a rename of it is as any other. Where that stays open asking again does
// not help, and the answer does not say that it would.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace ulsp::test {
namespace {

class EngineMcpWideBase : public McpFixture {};

TEST_F(EngineMcpWideBase, AMethodThatHundredsInheritIsRenamed) {
    std::string heirs = "from base import Base\n\n\nclass Beside:\n    def load(self):\n"
                        "        return 2\n";
    for (int i = 0; i < 300; ++i) {
        heirs += "\n\nclass Sub" + std::to_string(i) + "(Base):\n    pass\n";
    }
    spit(repo() / "base.py", "class Base:\n    def load(self):\n        return 1\n");
    spit(repo() / "heirs.py", heirs);
    spit(repo() / "use.py", "from heirs import Sub7\n\n\ndef run():\n    return Sub7().load()\n");
    start();
    const auto done =
        call("rename", R"({"handle":"base.py:Base.load","new_name":"fetch","apply":true})").text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "base.py"), "class Base:\n    def fetch(self):\n        return 1\n");
    EXPECT_NE(slurp(repo() / "use.py").find("Sub7().fetch()"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "heirs.py"), heirs); // another class, and its own method
}

TEST_F(EngineMcpWideBase, WhatStaysOpenIsNotAskedForAgain) {
    spit(repo() / "Soft.php", "<?php\ntrait Soft { function perform() {} }\n");
    spit(repo() / "User.php", "<?php\nclass Base {\n"
                              "  function perform(int $n) {}\n"
                              "  function perform(string $s) {}\n}\n"
                              "class User extends Base { use Soft; }\n");
    start();
    const auto said =
        call("rename", R"({"handle":"Soft::perform","new_name":"run","apply":true})").text;
    EXPECT_TRUE(said.starts_with("status: refused\n")) << said;
    EXPECT_NE(said.find("what else it runs instead of was not worked out"), std::string::npos)
        << said;
    EXPECT_EQ(said.find("fix: ask again"), std::string::npos) << said;
}

} // namespace
} // namespace ulsp::test
