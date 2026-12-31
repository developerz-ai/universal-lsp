// A public class of Java and the file that is called after it: no compiler takes the one without
// the other, so a rename of the class that left the file was a build that is broken.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace ulsp::test {
namespace {

class EngineMcpOwnFile : public McpFixture {
protected:
    std::string rename(const std::string& handle, const std::string& more = R"(,"apply":true)") {
        return call("rename", R"({"handle":")" + handle + R"(","new_name":"Chest")" + more + "}")
            .text;
    }

    bool there(const std::string& path) const { return fs::exists(repo() / path); }
};

const std::string kTill = "package shop;\npublic class Till {\n  public Till() {}\n"
                          "  public static class Slip {}\n}\n";
const std::string kChest = "package shop;\npublic class Chest {\n  public Chest() {}\n"
                           "  public static class Slip {}\n}\n";
const std::string kUse = "package web;\nimport shop.Till;\nclass Use {\n"
                         "  Object go() { return new Till(); }\n}\n";

TEST_F(EngineMcpOwnFile, GoesAlongWithAPublicClassOfJava) {
    spit(repo() / "shop/Till.java", kTill);
    spit(repo() / "web/Use.java", kUse);
    start();
    const auto preview = rename("shop/Till.java:Till", "");
    EXPECT_TRUE(preview.starts_with("status: preview\n")) << preview;
    EXPECT_NE(preview.find("rename from shop/Till.java\nrename to shop/Chest.java\n"
                           "--- a/shop/Till.java\n+++ b/shop/Chest.java\n"),
              std::string::npos)
        << preview;
    EXPECT_EQ(slurp(repo() / "shop/Till.java"), kTill);
    EXPECT_FALSE(there("shop/Chest.java"));

    const auto done = rename("shop/Till.java:Till");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find("; its file goes along: shop/Chest.java\n"), std::string::npos) << done;
    EXPECT_FALSE(there("shop/Till.java"));
    ASSERT_TRUE(there("shop/Chest.java"));
    EXPECT_EQ(slurp(repo() / "shop/Chest.java"), kChest);
    EXPECT_NE(slurp(repo() / "web/Use.java").find("import shop.Chest;"), std::string::npos);
    EXPECT_NE(slurp(repo() / "web/Use.java").find("new Chest();"), std::string::npos);
}

// Whatever is there by the new name stays, and nothing else is written either.
TEST_F(EngineMcpOwnFile, IsNotPutInThePlaceOfAnother) {
    const std::string other = "package shop;\nclass Other {}\n";
    spit(repo() / "shop/Till.java", kTill);
    spit(repo() / "shop/Chest.java", other);
    spit(repo() / "web/Use.java", kUse);
    start();
    const auto r = rename("shop/Till.java:Till");
    EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
    EXPECT_NE(r.find("shop/Chest.java"), std::string::npos) << r;
    EXPECT_EQ(slurp(repo() / "shop/Till.java"), kTill);
    EXPECT_EQ(slurp(repo() / "shop/Chest.java"), other);
    EXPECT_EQ(slurp(repo() / "web/Use.java"), kUse);
}

// Counter-examples: a class that is not public may stand in any file, one in a class stands in that
// of the outer one, and a file that has another name already keeps it.
TEST_F(EngineMcpOwnFile, StaysWhereNothingAsksForIt) {
    spit(repo() / "shop/Till.java", "package shop;\nclass Till {}\n");
    spit(repo() / "shop/Desk.java", "package shop;\npublic class Desk {\n"
                                    "  public static class Slip {}\n}\n");
    spit(repo() / "bank/Till.kt", "package bank\n\nclass Till\n");
    start();
    for (const auto& [handle, path] : {std::pair{"shop/Till.java:Till", "shop/Till.java"},
                                       std::pair{"shop/Desk.java:Desk.Slip", "shop/Desk.java"},
                                       std::pair{"bank/Till.kt:Till", "bank/Till.kt"}}) {
        const auto preview = rename(handle, "");
        EXPECT_TRUE(preview.starts_with("status: preview\n")) << preview;
        EXPECT_NE(preview.find(std::string("+++ b/") + path + "\n"), std::string::npos) << preview;
        EXPECT_EQ(preview.find("its file"), std::string::npos) << preview;
    }
}

// PHP finds a class by its file where the project says so, which nobody reads: it is told.
TEST_F(EngineMcpOwnFile, OfPhpIsNamed) {
    spit(repo() / "src/Till.php", "<?php\nnamespace Shop;\nclass Till {}\n");
    spit(repo() / "src/shapes.php", "<?php\nnamespace Shop;\nclass Desk {}\n");
    start();
    EXPECT_NE(rename("Till", "").find("(PSR-4), rename src/Till.php in the same change\n"),
              std::string::npos);
    EXPECT_EQ(rename("Desk", "").find("in the same change"), std::string::npos);
}

} // namespace
} // namespace ulsp::test
