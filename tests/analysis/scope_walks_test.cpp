// Walks the extractor makes over what a file nests or repeats: iterative, so a
// deep expression does not overflow a worker's stack. That they are made once
// per scope, so a scope's size times its imports is not their cost, is counted
// in scope_walks_work_test.cpp.
#include "project.hpp"
#include "small_stack.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <map>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

std::string repeated(std::string_view unit, std::size_t times) {
    std::string out;
    out.reserve(unit.size() * times);
    for (std::size_t i = 0; i < times; ++i) {
        out += unit;
    }
    return out;
}

constexpr std::size_t kDeep = 100'000;

// Where a Python import is visible depends on the `global` and `nonlocal` of the
// function it is in, and that function's body may nest as deep as it likes.
TEST(ScopeWalks, APythonFunctionsDeclarationsAreReadWithoutRecursion) {
    const auto text = "def setup():\n    import a\n    x = " + repeated("(\n", kDeep) + "1" +
                      repeated(")\n", kDeep) + "\n";
    const auto facts = test::extract("python", text);
    ASSERT_EQ(facts.imports.size(), 1U);
    EXPECT_FALSE(facts.imports.visible[0].empty());
}

// A Java switch reads the declared type of what it switches over, spelled with
// as many dots as the file has. tree-sitter's queries are slow on a tree that
// deep, so it is less deep, on a stack a recursive walk of it overflows.
TEST(ScopeWalks, AJavaTypesDottedNameIsReadWithoutRecursion) {
    test::on_a_stack_of(std::size_t{512} * 1024, [] {
        const auto text = "class C { void m() { a" + repeated(".b\n", 10'000) +
                          " n = null;\n switch (n) { case A: break; } } }\n";
        const auto facts = test::extract("java", text);
        EXPECT_NE(facts.defs.size(), 0U);
    });
}

// What a type is spelled with: followed as deep as anybody writes one. The line breaks keep
// it from being taken for a minified file.
TEST(ScopeWalks, ATypeIsReadNoDeeperThanAnybodyWritesOne) {
    test::on_a_stack_of(std::size_t{512} * 1024, [] {
        const auto script =
            test::extract("javascript", "/** @type {" + repeated("Promise<\n", 20'000) + "A" +
                                            repeated(">", 20'000) + "} */\nlet x = make();\n");
        EXPECT_EQ(script.defs.size(), 1U);
        const auto cpp = test::extract("cpp", "void f(" + repeated("A<\n", 1'000) + "int" +
                                                  repeated(">", 1'000) + " x);\n");
        EXPECT_EQ(cpp.defs.size(), 1U);
    });
}

/// The edges of `files`, worked out on a stack a call per file or name overflows.
std::string edges_on_a_small_stack(const std::map<std::string, std::string>& files) {
    std::string out;
    test::on_a_stack_of(std::size_t{1} << 20U, [&] {
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, files);
        out = test::reference_edges(g);
    });
    return out;
}

TEST(ScopeWalks, NamesThatStandForNamesEnd) {
    std::string aliases = "defmodule App do\n  alias Shop.A0, as: B0\n";
    for (int i = 1; i < 2'000; ++i) {
        aliases += "  alias B" + std::to_string(i - 1) + ", as: B" + std::to_string(i) + "\n";
    }
    static_cast<void>(
        edges_on_a_small_stack({{"lib/app.ex", aliases + "  def run, do: B1999.go()\nend\n"},
                                {"lib/shop.ex", "defmodule Shop.A0 do\n  def go, do: 1\nend\n"}}));
    const auto near = edges_on_a_small_stack(
        {{"lib/app.ex", "defmodule App do\n  alias Shop, as: S\n  alias S.A0, as: A\n"
                        "  def run, do: A.go()\nend\n"},
         {"lib/shop.ex", "defmodule Shop.A0 do\n  def go, do: 1\nend\n"}});
    EXPECT_NE(near.find("App.run -calls[resolved]-> lib/shop.ex:Shop.A0.go"), std::string::npos)
        << near;
    static_cast<void>(edges_on_a_small_stack(
        {{"use.py", "import a\ndef run(x: a" + repeated(".a", 5'000) + ".B):\n    x.go()\n"},
         {"a.py", "class B:\n    def go(self): ...\n"}}));
}

// `#[path]` lets each file name the next one, and one that named it.
TEST(ScopeWalks, RustFilesThatNameEachOtherEnd) {
    const std::string macros = "macro_rules! m { () => {} }\n";
    const auto names = [](const std::string& file) {
        return "#[macro_use]\n#[path = \"" + file + "\"]\nmod next;\n";
    };
    for (const std::string cfg : {"", "#[cfg(unix)]\n"}) {
        std::map<std::string, std::string> ring{
            {"src/lib.rs", cfg + names("a.rs") + "fn run() { m!(); crate::next::go(); }\n"},
            {"src/a.rs", cfg + names("b.rs") + cfg + names("a.rs") + "fn run() { m!(); }\n"},
            {"src/b.rs", cfg + names("a.rs") + cfg + names("lib.rs") + macros +
                             "pub fn go() { m!(); super::go(); }\n"}};
        EXPECT_NE(edges_on_a_small_stack(ring), "");
    }
    std::map<std::string, std::string> chain{
        {"src/lib.rs", names("f0.rs") + "fn run() { m!(); }\n"}};
    constexpr int files = 300;
    for (int i = 0; i < files; ++i) {
        chain["src/f" + std::to_string(i) + ".rs"] =
            i + 1 < files ? names("f" + std::to_string(i + 1) + ".rs")
                          : macros + "fn last() { m!(); crate::run(); }\n";
    }
    EXPECT_NE(edges_on_a_small_stack(chain), "");
}

} // namespace
