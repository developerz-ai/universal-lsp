// What the parser is given for a `using file = open();` of TypeScript, and for the `[]` of an
// imported type (parse/ts_unread.hpp).
#include "analysis/grammars.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_unread.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

bool parses(const std::string& source, std::string_view language = "typescript") {
    const auto tree = parse::parse({.language = find_grammar(language)->language,
                                    .bytes = source,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {});
    return !ts_node_has_error(ts_tree_root_node(tree.value().get()));
}

TEST(TsUsing, ADeclarationIsReadAsAConst) {
    for (const std::string given :
         {"using a = b();", "using a = b(), c = d();", "using a: T = b();", "using $a = b();",
          "await using a = b();", "await  using a\n= b();", "x()\nusing a = b()",
          "{ using a = b(); }", "for (using a of b) {}", "for (await using a of b) {}",
          "for await (using a of b) {}", "switch (x) { case 1: using a = b(); }",
          "if (x) { await using a = b() }"}) {
        const auto source = "async function f(x: T) {\n  " + given + "\n}\n";
        EXPECT_GE(parse::ts_using_declarations(source).size(), 1U) << given;
        EXPECT_TRUE(parses(source)) << given;
        EXPECT_TRUE(parses(source, "tsx")) << given;
    }
}

TEST(TsUsing, ANameIsLeftOne) {
    for (const std::string given :
         {"using = 1;", "using(a);", "using.a = 1;", "a.using = 1;", "using\na = b();",
          "for (using of b) {}", "for (using in b) {}", "x(using === y, using);",
          "f({ using: a });", "using => using;", "let using: T = b;", "return using;",
          "await using;", "x = y ? using : a;", "reusing = 1;"}) {
        const auto source = "async function f(x: T) {\n  " + given + "\n}\n";
        EXPECT_EQ(parse::ts_using_declarations(source).size(), 0U) << given;
    }
    // A sentence has no statement in it.
    EXPECT_EQ(parse::ts_using_declarations("// by using a: b\n/* using a = b */\nf('using a: b')\n")
                  .size(),
              0U);
}

// The name of the block hides the one outside it.
TEST(TsUsing, WhatTheBlockSaysOfItIsNotTheOuterOne) {
    const std::string text =
        "const dir = \"/t\";\nfunction one() { using dir = tmp(); join(dir); }\n"
        "async function two() {\n  await using dir = tmp();\n  join(dir);\n}\n"
        "function three() { for (using dir of all()) { join(dir); } }\n"
        "function four() { join(dir); }\n";
    for (const std::string file : {"a.ts", "b.tsx", "c.js"}) {
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, {{file, text}});
        EXPECT_EQ(test::reference_edges(g), file + ":four -reads[resolved]-> " + file + ":dir\n");
    }
}

// A definition of the file, from its first word on.
TEST(TsUsing, AtTheTopItIsADefinition) {
    const std::string text = "await using store = open();\nexport function go() { store.run(); }\n";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.ts", text}, {"b.js", text}});
    EXPECT_EQ(test::reference_edges(g), "a.ts:go -reads[resolved]-> a.ts:store\n"
                                        "b.js:go -reads[resolved]-> b.js:store\n");
}

TEST(TsImportArrays, AreReadAsTheTypeOfOne) {
    for (const std::string given :
         {"let a: import('./a').Item[];", "let a: import(\"./a\").B.Item[][];",
          "let a: import('./a').Item[ ];",
          "type R = { a: import('./a').Item[]; b: import('./b').Item[] };",
          "function g(a: import('./a').Item[]): import('./a').Item[] {}"}) {
        const auto source = "export namespace N {\n  " + given + "\n}\n";
        EXPECT_TRUE(parses(source)) << given;
        EXPECT_TRUE(parses(source, "tsx")) << given;
        EXPECT_GE(parse::ts_import_arrays(source).size(), 2U) << given;
    }
    for (const std::string given :
         {"let a: import('./a').Item;", "let a: import('./a').Item['name'];",
          "const a = import('./a').then((m) => m.all[0]);", "const a = import(`./a`), b = [];",
          "let a: Array<import('./a').Item>;", "reimport('./a').b[c];"}) {
        EXPECT_EQ(parse::ts_import_arrays(given).size(), 0U) << given;
    }
}

} // namespace
