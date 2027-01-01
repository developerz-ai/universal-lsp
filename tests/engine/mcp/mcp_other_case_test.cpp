// PHP takes `new TILL` for a Till: a rename asks about what spells the name in another case, and
// writes it where it is allowed to.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace ulsp::test {
namespace {

class EngineMcpOtherCase : public McpFixture {
protected:
    void SetUp() override {
        McpFixture::SetUp();
        spit(repo() / "shop.php", "<?php\nnamespace Shop;\nclass Till {\n"
                                  "    public function open() { return 1; }\n"
                                  "    public function two() { return $this->OPEN(); }\n}\n");
        spit(repo() / "use.php", kUse);
        start();
    }

    std::string rename(const std::string& handle, const std::string& to, const std::string& more) {
        return call("rename", R"({"handle":")" + handle + R"(","new_name":")" + to +
                                  R"(","apply":true)" + more + "}")
            .text;
    }

    const std::string kUse = "<?php\nuse Shop\\Till;\nfunction go(TILL $t) {\n"
                             "    return new Till() == $t;\n}\n";
};

TEST_F(EngineMcpOtherCase, StopsARename) {
    const auto r = rename("Shop\\\\Till", "Desk", "");
    EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
    EXPECT_NE(r.find("- use.php:3  "), std::string::npos) << r;
    EXPECT_EQ(slurp(repo() / "use.php"), kUse);
}

TEST_F(EngineMcpOtherCase, IsWrittenWhereItIsAllowed) {
    const auto r = rename("Shop\\\\Till", "Desk", R"(,"allow_heuristic":true)");
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    EXPECT_EQ(slurp(repo() / "use.php"), "<?php\nuse Shop\\Desk;\nfunction go(Desk $t) {\n"
                                         "    return new Desk() == $t;\n}\n");
}

TEST_F(EngineMcpOtherCase, StopsAnEditThatTakesTheMethodAway) {
    const auto r =
        call("edit_symbol", R"({"handle":"Shop\\Till::open","op":"delete","apply":true})").text;
    EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
    EXPECT_NE(r.find("- shop.php:5  "), std::string::npos) << r;
}

class EngineMcpOtherCaseTaken : public McpFixture {};

// What is written there means what the file calls so, as where the name was spelled alike.
TEST_F(EngineMcpOtherCaseTaken, IsNotWrittenWhereTheNewNameIsSomethingElse) {
    const std::string use = "<?php\nnamespace Shop;\nuse Bank\\Desk;\n$t = new TILL();\n";
    spit(repo() / "shop.php", "<?php\nnamespace Shop;\nclass Till {}\n");
    spit(repo() / "use.php", use);
    start();
    const auto r = call("rename", R"({"handle":"Shop\\Till","new_name":"Desk","apply":true,)"
                                  R"("allow_heuristic":true})")
                       .text;
    EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
    EXPECT_NE(r.find("- use.php:3  use Bank\\Desk;\n"), std::string::npos) << r;
    EXPECT_EQ(slurp(repo() / "use.php"), use);
}

} // namespace
} // namespace ulsp::test
