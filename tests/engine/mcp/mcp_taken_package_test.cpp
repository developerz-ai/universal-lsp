// A package of Java or Kotlin spans the source roots of a program, and what is in it is nearer to
// its files than `import u.*`: a rename that looked beside the file alone wrote `new Desk()` where
// that is another class from then on.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>

namespace ulsp::test {
namespace {

struct Spanned {
    std::string test;
    std::string handle;
    std::string to;
    std::map<std::string, std::string> files;
    std::string told;   // what stops it, `path:line  code`; "" for nothing
    std::string beside; // what is told and stops nothing
};

std::ostream& operator<<(std::ostream& out, const Spanned& c) {
    return out << c.test;
}

const std::string kTill = "package u;\n\npublic class Till {\n}\n";
const std::string kDesk = "package a;\n\nclass Desk {\n}\n";
const std::string kUse = "package a;\n\nimport u.*;\n\nclass A {\n"
                         "    Object go() { return new Till(); }\n}\n";

class EngineMcpTakenPackage : public McpFixture, public testing::WithParamInterface<Spanned> {};

TEST_P(EngineMcpTakenPackage, SpansTheSourceRootsOfItsModule) {
    const Spanned& c = GetParam();
    for (const auto& [path, text] : c.files) {
        spit(repo() / path, text);
    }
    start();
    const auto done = call("rename", R"({"handle":")" + c.handle + R"(","new_name":")" + c.to +
                                         R"(","apply":true})")
                          .text;
    const std::string title = "`" + c.to + "` is something else there too, and ";
    if (c.told.empty()) {
        EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
        EXPECT_EQ(done.find(title) != std::string::npos, !c.beside.empty()) << done;
        EXPECT_NE(
            done.find(c.beside.empty() ? "" : title + "may stand beside it (1):\n- " + c.beside),
            std::string::npos)
            << done;
        return;
    }
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find(title + "one of them hides the other (1):\n- " + c.told + "\n"),
              std::string::npos)
        << done;
    for (const auto& [path, text] : c.files) {
        EXPECT_EQ(slurp(repo() / path), text) << "nothing was written";
    }
}

INSTANTIATE_TEST_SUITE_P(
    Jvm, EngineMcpTakenPackage,
    testing::Values(
        Spanned{"InTwoRootsJava",
                "src1/u/Till.java:Till",
                "Desk",
                {{"src1/u/Till.java", kTill}, {"src1/a/A.java", kUse}, {"src2/a/Desk.java", kDesk}},
                "src2/a/Desk.java:3  class Desk",
                ""},
        Spanned{"MainForItsTestsJava",
                "src/main/java/u/Till.java:Till",
                "Desk",
                {{"src/main/java/u/Till.java", kTill},
                 {"src/test/java/a/A.java", kUse},
                 {"src/main/java/a/Desk.java", kDesk}},
                "src/main/java/a/Desk.java:3  class Desk",
                ""},
        // Main is not compiled with its tests.
        Spanned{"TheTestsForMainJava",
                "src/main/java/u/Till.java:Till",
                "Desk",
                {{"src/main/java/u/Till.java", kTill},
                 {"src/main/java/a/A.java", kUse},
                 {"src/test/java/a/Desk.java", kDesk}},
                "",
                ""},
        Spanned{"AnotherModuleJava",
                "one/src/main/java/u/Till.java:Till",
                "Desk",
                {{"one/src/main/java/u/Till.java", kTill},
                 {"one/src/main/java/a/A.java", kUse},
                 {"two/src/main/java/a/Desk.java", kDesk}},
                "",
                "two/src/main/java/a/Desk.java:3  class Desk"},
        // The renamed one is of the package itself: the tests of it have both.
        Spanned{"ItsOwnOfTheTestsJava",
                "src/main/java/a/Till.java:Till",
                "Desk",
                {{"src/main/java/a/Till.java", "package a;\n\nclass Till {\n}\n"},
                 {"src/test/java/a/Desk.java", kDesk}},
                "src/test/java/a/Desk.java:3  class Desk",
                ""},
        // What the tests call by the new name until then is nobody's here.
        Spanned{"WhatItsTestsMeanKotlin",
                "src/main/kotlin/a/Till.kt:load",
                "fetch",
                {{"src/main/kotlin/a/Till.kt", "package a\n\nfun load(n: Int) = n\n"},
                 {"src/test/kotlin/a/TillTest.kt",
                  "package a\n\nimport org.desk.*\n\nfun go() = fetch(1)\n"}},
                "src/test/kotlin/a/TillTest.kt:5  fun go() = fetch(1)",
                ""}),
    [](const auto& each) { return each.param.test; });

} // namespace
} // namespace ulsp::test
