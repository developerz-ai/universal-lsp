// Go 1.26's `new(value)` is no error to the parser, and what is called in it is a call
// (parse/go_new.hpp).
#include "analysis/grammars.hpp"
#include "analysis/parse/go_new.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

bool parses(const std::string& source) {
    const auto tree = parse::parse({.language = find_grammar("go")->language,
                                    .bytes = source,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {});
    return !ts_node_has_error(ts_tree_root_node(tree.value().get()));
}

TEST(GoNew, OfAValueIsReadAsTheValue) {
    for (const std::string given :
         {"\"a\"", "`a`", "'a'", "5", "-5", "!on", "&x", "true", "limit + 1", "a.b.c()", "int32(5)",
          "T{on: true}", "kit.T{}", "time.Now().Add(5)", "names[0].id", "*p + 1",
          "pair[int, string]{}", " /* one */ help(\"new(\")"}) {
        const auto source = "package a\n\nfunc f() { g(new(" + given + "), 1) }\n";
        EXPECT_EQ(parse::go_new_of_values(source).size(), 1U) << given;
        EXPECT_TRUE(parses(source)) << given;
    }
}

TEST(GoNew, OfATypeIsLeft) {
    for (const std::string given : {"T", "kit.T", "*T", "[]string", "[4]int", "map[string]int",
                                    "struct{ a int }", "interface{ F() }", "func(a int) string",
                                    "chan int", "pair[int, string]", "kit.Set[T]"}) {
        const auto source = "package a\n\nfunc f() { g(new(" + given + "), 1) }\n";
        EXPECT_EQ(parse::go_new_of_values(source).size(), 0U) << given;
        EXPECT_TRUE(parses(source)) << given;
    }
}

TEST(GoNew, IsNoWordOfAnotherThing) {
    const auto count = [](const std::string& text) {
        return parse::go_new_of_values("package a\n" + text).size();
    };
    EXPECT_EQ(count("// new(5)\n/* new(5) */\nvar a = \"new(5)\" + `new(5)`\n"), 0U);
    EXPECT_EQ(count("func f() { x.new(5); renew(5); new (5) }\n"), 1U);
    EXPECT_EQ(count("func new(a int) T { return T{} }\nvar a = new(5)\n"), 0U);
    EXPECT_EQ(count("var a = new("), 0U);
    EXPECT_EQ(count("var a = new(\""), 1U);
}

// A method called `new` is a definition, and `new(5)` beside it is still Go's own.
TEST(GoNew, AMethodOfThatNameIsLeft) {
    const auto defines = [](const std::string& source, const std::string& name) {
        EXPECT_TRUE(parses(source)) << source;
        return test::find_def(test::extract("go", source), name) != extract::kNone;
    };
    const std::string pool = "package a\n\ntype Pool struct{}\n\n";
    for (const std::string takes : {"", "size int", "size, more int", "ctx context.Context",
                                    "s ...string", "f func(int) T"}) {
        for (const std::string receiver :
             {"(p *Pool)", "(Pool)", "(p *Pool[T, U])", "( /* ) */ p Pool )"}) {
            const auto source =
                pool + "func " + receiver + " new(" + takes + ") *int { return new(5) }\n";
            EXPECT_TRUE(defines(source, "Pool.new")) << source;
            EXPECT_EQ(parse::go_new_of_values(source).size(), 1U) << source;
        }
        const auto source =
            "package a\n\ntype Maker interface {\n\tClose(a struct{ n int })\n\tnew(" + takes +
            ")\n}\n\ntype One interface{ new(" + takes + ") }\n\nvar n = new(5)\n";
        EXPECT_TRUE(defines(source, "Maker.new")) << source;
        EXPECT_TRUE(defines(source, "One.new")) << source;
        EXPECT_EQ(parse::go_new_of_values(source).size(), 1U) << source;
    }
    // What a function without a name gives, and what is behind an interface's body.
    EXPECT_EQ(parse::go_new_of_values("package a\nvar f = func(a int) *int { return new(a + 1) }\n"
                                      "var g interface{ F() } = h(new(5))\n")
                  .size(),
              2U);
}

TEST(GoNew, WhatItIsGivenIsUsed) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.go", "package a\n\nfunc helper(s string) string { return s }\n\n"
                            "func use() *string {\n\treturn new(helper(\"y\"))\n}\n"}});
    EXPECT_EQ(test::reference_edges(g), "a.go:use -calls[resolved]-> a.go:helper\n");
}

} // namespace
