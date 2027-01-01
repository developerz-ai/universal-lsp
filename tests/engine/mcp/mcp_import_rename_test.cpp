// Where an import binds the end of what it names, `import shop.desk.Till`, code writes that end
// alone. A rename writes the statement and the use, or it writes neither and names both.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using Files = std::vector<std::pair<std::string, std::string>>;

std::string named(std::string text, const std::string& name) {
    for (auto at = text.find('$'); at != std::string::npos; at = text.find('$', at)) {
        text.replace(at, 1, name);
        at += name.size();
    }
    return text;
}

class EngineMcpImportRename : public McpFixture {
protected:
    void write(const Files& files, const std::string& name) {
        for (const auto& [path, text] : files) {
            spit(repo() / named(path, name), named(text, name));
        }
        start();
    }

    std::string rename(const std::string& handle, const std::string& now,
                       const std::string& more = "") {
        return call("rename", R"({"handle":")" + handle + R"(","new_name":")" + now +
                                  R"(","apply":true)" + more + "}")
            .text;
    }
};

struct Import {
    std::string test;
    Files files; // `$` in them is the name, in a path too
    /// Of a language that proves less: refused with each use named, and written once allowed.
    bool guessed = false;
};

std::ostream& operator<<(std::ostream& out, const Import& i) {
    return out << i.test;
}

class EngineMcpImportOf : public EngineMcpImportRename,
                          public testing::WithParamInterface<Import> {};

TEST_P(EngineMcpImportOf, IsRenamedWithWhatItBinds) {
    const auto& [test, files, guessed] = GetParam();
    write(files, "Till");
    auto done = rename("Till", "Chest");
    if (guessed) {
        EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
        for (const auto& [path, text] : files) {
            EXPECT_EQ(slurp(repo() / named(path, "Till")), named(text, "Till")) << path;
        }
        done = rename("Till", "Chest", R"(,"allow_heuristic":true)");
    }
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    for (const auto& [path, text] : files) {
        const auto now = repo() / named(path, "Chest");
        ASSERT_TRUE(fs::exists(now)) << now << "\n" << done;
        EXPECT_EQ(slurp(now), named(text, "Chest")) << path << "\n" << done;
        EXPECT_EQ(fs::exists(repo() / named(path, "Till")), named(path, "Till") == path) << path;
    }
}

INSTANTIATE_TEST_SUITE_P(
    Languages, EngineMcpImportOf,
    testing::Values(
        Import{"Java",
               {{"shop/desk/$.java", "package shop.desk;\npublic class $ {\n"
                                     "  public static int open() { return 1; }\n}\n"},
                {"web/Use.java", "package web;\nimport shop.desk.$;\nclass Use {\n"
                                 "  int go() { return $.open(); }\n}\n"}}},
        Import{"Kotlin",
               {{"shop/Desk.kt", "package shop.desk\n\nclass $ {\n    fun open() = 1\n}\n"},
                {"web/Use.kt", "package web\n\nimport shop.desk.$\n\nfun go() = $().open()\n"}}},
        Import{"Php",
               {{"src/Desk.php", "<?php\nnamespace Shop\\Desk;\nclass $ {\n"
                                 "  static function open() { return 1; }\n}\n"},
                {"src/use.php", "<?php\nnamespace Web;\nuse Shop\\Desk\\$;\n"
                                "function go() { return $::open(); }\n"}}},
        Import{"Csharp",
               {{"Desk.cs", "namespace Shop.Desk;\npublic class $ {\n"
                            "  public static int Open() { return 1; }\n}\n"},
                {"Use.cs", "using Shop.Desk;\nnamespace Web;\nclass Use {\n"
                           "  int Go() { return $.Open(); }\n}\n"}}},
        Import{"Rust",
               {{"Cargo.toml", "[package]\nname = \"m\"\nversion = \"0.1.0\"\n"},
                {"src/lib.rs", "pub mod desk;\nuse desk::$;\npub fn go() -> $ {\n    $ {}\n}\n"},
                {"src/desk.rs", "pub struct $ {}\n"}}},
        Import{"Scala",
               {{"Desk.scala", "package shop.desk\n\nobject $ {\n  def open: Int = 1\n}\n"},
                {"Use.scala", "package web\n\nimport shop.desk.$\n\nobject Use {\n"
                              "  def go: Int = $.open\n}\n"}},
               true},
        Import{"Haskell",
               {{"Shop/Desk.hs", "module Shop.Desk where\n\ndata $ = Row Int\n"},
                {"Main.hs", "module Main where\n\nimport Shop.Desk ($)\n\n"
                            "go :: $ -> $\ngo x = x\n"}},
               true}),
    [](const auto& test) { return test.param.test; });

/// Go names a package by its directory in the import and by its `package` clause in code: neither
/// follows of the other, so a directory with Go in it is not moved.
TEST_F(EngineMcpImportRename, OfAGoPackageIsNoHalfOne) {
    const Files files{{"go.mod", "module m\n\ngo 1.22\n"},
                      {"desk/$/till.go", "package $\n\nfunc Open() int { return 1 }\n"},
                      {"main.go", "package main\n\nimport \"m/desk/$\"\n\n"
                                  "func main() { $.Open() }\n"}};
    for (const auto& [path, text] : files) {
        spit(repo() / named(path, "till"), named(text, "till"));
    }
    start();
    const auto done = rename("desk/till", "desk/chest");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_EQ(slurp(repo() / "main.go"), named(files.back().second, "till"));
}

/// What names a namespace by its end alone: there the rename wrote the whole names, and said
/// nothing of these.
struct Namespace {
    std::string test;
    Files files;
    std::string handle;
    std::vector<std::string> lines; // that name it by its end
};

std::ostream& operator<<(std::ostream& out, const Namespace& n) {
    return out << n.test;
}

class EngineMcpNamespaceOf : public EngineMcpImportRename,
                             public testing::WithParamInterface<Namespace> {};

TEST_P(EngineMcpNamespaceOf, IsToldWhereItsEndNamesIt) {
    const auto& [test, files, handle, lines] = GetParam();
    write(files, "");
    const auto done = rename(handle, "Shelf");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    for (const auto& line : lines) {
        EXPECT_NE(done.find("\n- " + line + "\n"), std::string::npos) << line << "\n" << done;
    }
    EXPECT_EQ(done.find("a Desk"), std::string::npos) << "a comment: " << done;
    for (const auto& [path, text] : files) {
        EXPECT_EQ(slurp(repo() / path), text) << path;
    }
}

INSTANTIATE_TEST_SUITE_P(
    Languages, EngineMcpNamespaceOf,
    testing::Values(
        Namespace{"Php",
                  {{"src/Till.php", "<?php\nnamespace Shop\\Desk;\nclass Till {\n"
                                    "  static function open() { return 1; }\n}\n"},
                   {"src/use.php", "<?php\nnamespace Web;\nuse Shop\\Desk;\n// a Desk\\Till\n"
                                   "function go() { return Desk\\Till::open(); }\n"},
                   {"src/near.php", "<?php\nnamespace Shop;\n"
                                    "function near() { return Desk\\Till::open(); }\n"}},
                  "Shop\\\\Desk",
                  {"src/use.php:5  function go() { return Desk\\Till::open(); }",
                   "src/near.php:3  function near() { return Desk\\Till::open(); }"}},
        Namespace{"Csharp",
                  {{"Till.cs", "namespace Shop.Desk {\n  public class Till {\n"
                               "    public static int Open() { return 1; }\n  }\n}\n"},
                   {"Use.cs", "namespace Shop {\n  // a Desk.Till\n  class Use {\n"
                              "    int Go() { return Desk.Till.Open(); }\n  }\n}\n"}},
                  "Shop.Desk",
                  {"Use.cs:4  int Go() { return Desk.Till.Open(); }"}},
        Namespace{"Scala",
                  {{"Till.scala", "package shop.Desk\n\nobject Till {\n  def open: Int = 1\n}\n"},
                   {"Use.scala", "package web\n\nimport shop.Desk\n\nobject Use {\n"
                                 "  // a Desk.Till\n  def go: Int = Desk.Till.open\n}\n"}},
                  "shop.Desk",
                  {"Use.scala:7  def go: Int = Desk.Till.open"}}),
    [](const auto& test) { return test.param.test; });

} // namespace
} // namespace ulsp::test
