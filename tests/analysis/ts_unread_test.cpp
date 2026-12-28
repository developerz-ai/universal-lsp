// What the parser is given for a `using file = open();` of TypeScript, for the `[]` of an imported
// type and for a member that begins with `<` (parse/ts_unread.hpp).
#include "analysis/grammars.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_unread.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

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

TEST(TsGenericSignatures, EndTheMemberBeforeThem) {
    const std::string first = "  (handler: H): App";
    for (const std::string& given : std::vector<std::string>{
             first + "\n  <E>(handler: H<E>): App\n",
             first + " // app.get(handler)\n  <E>(h: H<E>): App\n",
             first + "\n\n  // it's app.get(path)\n  <E>(h: H<E>): App\n",
             first + "\n  /* a, b */\n  <\n    E extends Env = Pick<Env, 'a' | 'b'>,\n    F = E\n"
                     "  >(\n    ...h: [H<E>, (c: C) => void] // don't\n  ): App\n",
             "  <E>(h: H<E>): App\n  <F>(h: H<F>): App\n  <G>(h: H<G>): App\n",
             "  url: 'http://x'\n  <const E>(h: E): App\n", "  all: App[]\n  <E>(h: E): App\n",
             "  all: Map<string, App>\n  <E>(h: E): App\n",
             "  in: {\n    a: App\n    <E>(h: E): App\n  }\n", "  a: App\n  <E>(h: E)\n"}) {
        for (const std::string around : {"interface On ", "type On = "}) {
            const auto source = around + "{\n" + given + "}\nexport type After = 1\n";
            EXPECT_GE(parse::ts_generic_signatures(source).size(), 1U) << source;
            EXPECT_TRUE(parses(source)) << source;
            EXPECT_TRUE(parses(source, "tsx")) << source;
        }
    }
}

TEST(TsGenericSignatures, NothingElseIsMadeOne) {
    for (const std::string given :
         {"interface On {\n  <E>(h: E): App\n}", "interface On {\n  a: App;\n  <E>(h: E): App\n}",
          "interface On {\n  a: App,\n  <E>(h: E): App\n}",
          "const f = (a: A) =>\n  <T>(x: T): T => x;", "const f =\n  <T>(x: T): T => x;",
          "g(\n  <T>(x: T): T => x,\n  <T>(x: T): T => x,\n);", "const less = a\n  < b;",
          "type F =\n  | A\n  | (\n  <T>(x: T) => T);",
          // A call with a type, of the value on the line before.
          "const y = ok ? f\n  <T>(x) : z;", "const o = { a: ok ? f\n  <T>(x) : z };",
          "type F = A\nconst y = ok ? f\n  <T>(x) : z;",
          // The name of a method, and `new`, on a line of their own.
          "interface On {\n  a: App\n  open\n  <T>(x: T): T\n}",
          "interface On {\n  a: App\n  new\n  <T>(x: T): T\n}",
          // The type of a function, which the member before goes on with.
          "interface On {\n  a: App extends\n  <T>(x: T) => T ? A : B\n}",
          "interface On {\n  a: new\n  <T>(x: T) => T\n}",
          // No code to a compiler: arguments of a type stand on its line. The grammar reads them.
          "interface On { a: Map\n  <string, number> }"}) {
        EXPECT_EQ(parse::ts_generic_signatures(given).size(), 0U) << given;
        EXPECT_TRUE(parses(given)) << given;
    }
    // An element is no signature, whatever stands in it.
    const std::string page = "const page = (\n  <p>\n    hello\n    <b>(world)</b>\n"
                             "    <Row<Item> key=\"a\">(all): some</Row>\n  </p>\n);\n";
    EXPECT_EQ(parse::ts_generic_signatures(page).size(), 0U);
    EXPECT_TRUE(parses(page, "tsx"));
}

// One in the parameters of another: each before its own `<`, in the order of the text.
TEST(TsGenericSignatures, OneMayStandInAnother) {
    const std::string given = "interface On {\n  a: A\n  <T extends {\n    b: B\n"
                              "    <E>(h: E): B\n  }>(x: T): T\n}";
    const auto found = parse::ts_generic_signatures(given);
    ASSERT_EQ(found.size(), 2U);
    EXPECT_EQ(found[0].end, given.find("<T"));
    EXPECT_EQ(found[1].end, given.find("<E"));
    EXPECT_TRUE(parses(given));
}

// The same text where it is no code, and where what looks like the start of that is none.
TEST(TsGenericSignatures, ATextThatIsQuotedStaysAsItIs) {
    const std::string on = "interface On {\n  (h: H): App\n  <E>(h: E): App\n}";
    for (const std::string& given : std::vector<std::string>{
             "const t = `hello\n  <T>(x: T): T`;", "const code = `\n" + on + "\n`;",
             "const code = `${of(`a`, { b: '`' })} \\`\n" + on + "\n`;", "/*\n" + on + "\n*/"}) {
        EXPECT_EQ(parse::ts_generic_signatures(given).size(), 0U) << given;
        EXPECT_TRUE(parses(given)) << given;
        auto and_code = given;
        and_code.append("\n").append(on);
        EXPECT_EQ(parse::ts_generic_signatures(and_code).size(), 1U) << and_code;
    }
    for (const std::string given :
         {"const quote = /[`/]/;\n", "const half = a / b;\n", "// don't `\n", "type = 3;\n",
          "const f = () => /`/.test(a);\n", "import type A from './a';\n",
          // A regular expression in the code of a template, and what only looks like one.
          "const s = `${x.replace(/[`]/g, '')}`;\n", "const s = `${x.replace(/}/g, '`')}`;\n",
          "const s = `${of(() => /`/)} ${`${/`/.source}`}`;\n", "const s = `${a / b} / ${c}`;\n",
          "const s = `${wide! / 2} / ${i++ / 2} / ${c}`;\n", "const n = i++ / 2, s = `/`;\n",
          "const n = wide! / 2, s = `/`;\n",
          // The `!` before one, a name that is a keyword elsewhere, the bracket of a condition.
          "function f(x) { return!/`/.test(x); }\n", "const no = !/`/.test(a), s = `/`;\n",
          "const n = box.return / 2, s = `/`;\n", "const n = box.return! / 2, s = `/`;\n",
          "const s = `${box.return / 2} / ${c}`;\n", "const s = `${box?.in / 2} / ${c}`;\n",
          "if (a(b)) /`/.test(c); else /`/.test(d);\n",
          "const s = `${(() => { if (`${x}`) /`/.test(x); })()}`;\n",
          "const s = `${`${x}` / 2} / ${c}`;\n", "const n = of(a) / 2, s = `/`;\n",
          "const all = [.../`/[Symbol.split](a)];\n", "const n = box.if(a) / 2, s = `/`;\n"}) {
        EXPECT_EQ(parse::ts_generic_signatures(given + on).size(), 1U) << given;
    }
    // A template without an end: which text is code, nobody knows.
    EXPECT_EQ(parse::ts_generic_signatures(on + "\nconst t = `").size(), 0U);
}

// What stood behind such a type was no definition, and a use of it a guess.
TEST(TsGenericSignatures, TheTypesBehindOneAreDefinitions) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(
        g, {{"types.ts", "export interface On {\n  (h: string): Env\n\n  // twice\n"
                         "  <E extends Env>(...h: [E, E]): Env\n  <E>(p: string, h: E): Env\n}\n"
                         "export type Env = { bindings: string }\n"},
            {"use.ts", "import type { Env } from './types'\nexport let env: Env\n"}});
    EXPECT_NE(test::reference_edges(g).find("-> types.ts:Env\n"), std::string::npos)
        << test::reference_edges(g);
}

// Every `<` of a hostile text asks how it closes: the whole file is not read for each.
TEST(TsGenericSignatures, ATextOfOpenBracketsEnds) {
    std::string open;
    for (int i = 0; i < 200'000; ++i) {
        open += "a\n <T,";
    }
    EXPECT_EQ(parse::ts_generic_signatures(open).size(), 0U);
    // The end of a comment that never began: what is before it is not searched for each.
    open.clear();
    for (int i = 0; i < 200'000; ++i) {
        open += "*/\n <T>(x: T): T";
    }
    EXPECT_EQ(parse::ts_generic_signatures(open).size(), 0U);
    // What opens and never ends, each time anew.
    for (const std::string part :
         {"interface a {", "type a<", "type a = {", "`${", "=/[", "'", "`${/["}) {
        open = "\n <T>(";
        // Each `/` is asked for its end over a thousand bytes, and no more.
        const int times = part.ends_with("/[") ? 20'000 : 200'000;
        for (int i = 0; i < times; ++i) {
            open += part;
        }
        EXPECT_EQ(parse::ts_generic_signatures(open).size(), 0U) << part;
    }
}

} // namespace
