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

} // namespace
} // namespace ulsp::test
