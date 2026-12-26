// What belongs to a definition (extract/def_extents.hpp), in every language with a construct
// that does: decorators, attributes, annotations, template heads, `export`, doc comments,
// Elixir's `@doc` and `@spec`, Go's directives. And what is left of a file once one definition
// is cut out of it: the others, each as it was.
#include "analysis/extract/def_extents.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <ostream>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

struct Read {
    extract::FileFacts facts;
    extract::DefExtents extents;
};

Read read(std::string_view language, std::string_view text, std::uint32_t row) {
    const auto& registry = parse::LanguageRegistry::builtin();
    Read out;
    out.extents.row = row;
    auto facts = extract::extract_file_facts(
        *registry.find(language), text,
        {.registry = &registry, .stop = {}, .skip = {}, .extents = &out.extents});
    out.facts = std::move(facts).value();
    return out;
}

/// The first definition named `name`; `name#2`: the second.
std::uint32_t row_of(const extract::FileFacts& facts, std::string_view name) {
    const auto hash = name.find('#');
    auto nth = hash == std::string_view::npos ? 1 : name.back() - '0';
    for (std::uint32_t row = 0; row < facts.defs.size(); ++row) {
        if (facts.str(facts.defs.name[row]) == name.substr(0, hash) && --nth == 0) {
            return row;
        }
    }
    ADD_FAILURE() << "no definition " << name;
    return 0;
}

struct Case {
    std::string_view language;
    std::string_view text; // `«` and `»` around what belongs to the definition
    std::string_view name;
    std::string_view left; // of the text, once it is cut; "?": not certain
};

void PrintTo(const Case& c, std::ostream* out) {
    *out << c.language << " " << c.name << ": " << c.text;
}

class DefExtents : public testing::TestWithParam<Case> {};

TEST_P(DefExtents, HoldWhatBelongsToTheDefinitionAndLeaveTheRest) {
    const Case& c = GetParam();
    constexpr std::string_view open = "«";
    constexpr std::string_view shut = "»";
    std::string text(c.text);
    const auto begin = text.find(open);
    text.erase(begin, open.size());
    const auto end = text.find(shut);
    text.erase(end, shut.size());

    const auto row = row_of(read(c.language, text, extract::kNone).facts, c.name);
    const auto [facts, extents] = read(c.language, text, row);
    const auto [from, to] = extents.target.whole;
    EXPECT_EQ(text.substr(from, to - from), text.substr(begin, end - begin));
    std::string left = text;
    for (auto cut = extents.target.cut.rbegin(); cut != extents.target.cut.rend(); ++cut) {
        left.erase(cut->begin, cut->end - cut->begin);
    }
    EXPECT_EQ(extents.target.cut.empty(), !extents.target.uncertain.empty());
    EXPECT_EQ(extents.target.cut.empty() ? "?" : left, c.left) << extents.target.uncertain;
}

INSTANTIATE_TEST_SUITE_P(
    Python, DefExtents,
    testing::Values(
        Case{"python",
             "# Kept.\n\n«# Doc.\n@cache\n@wraps(f)\ndef a():\n    return 1»\n\n\ndef b(): pass\n",
             "a", "# Kept.\n\n\n\ndef b(): pass\n"},
        Case{"python",
             "class A:\n    «@property\n    def x(self):\n        return 1»\n\n    y = 2\n", "x",
             "class A:\n\n    y = 2\n"},
        Case{"python", "class A:\n    «def x(self):\n        return 1»\n", "x", "?"},
        Case{"python", "«LOW = 3»; HIGH = 5\n", "LOW", "HIGH = 5\n"},
        Case{"python", "LOW = 3; «HIGH = 5»\n", "HIGH", "LOW = 3;\n"},
        Case{"python", "«LOW = 3»  # the least\nHIGH = 5\n", "LOW", "HIGH = 5\n"}));

INSTANTIATE_TEST_SUITE_P(
    TypeScript, DefExtents,
    testing::Values(
        Case{"typescript", "«/** Doc. */\n@Injectable()\nexport class A {}»\nclass B {}\n", "A",
             "class B {}\n"},
        Case{"typescript",
             "class A {\n  «/** Doc. */\n  @Get('/')\n  run() {}»\n\n  stop() {}\n}\n", "run",
             "class A {\n\n  stop() {}\n}\n"},
        Case{"typescript", "export const «a = 1», b = 2;\n", "a", "export const b = 2;\n"},
        Case{"typescript", "export const a = 1, «b = 2»;\n", "b", "export const a = 1;\n"},
        Case{"typescript", "const x = 0;\n«export const a = 1;» // one\nconst b = 2;\n", "a",
             "const x = 0;\nconst b = 2;\n"},
        Case{"typescript", "export enum E { «A», B }\n", "A", "export enum E { B }\n"},
        Case{"typescript", "export enum E {\n  A, // a\n  «B» // b\n}\n", "B",
             "export enum E {\n  A // a\n}\n"},
        Case{"typescript", "«export function a() {}» export function b() {}\n", "a",
             "export function b() {}\n"},
        Case{"typescript", "interface I { «a: number»; b: string }\n", "a",
             "interface I { b: string }\n"},
        Case{"typescript", "«declare function a(): void;»\nfunction b() {}\n", "a",
             "function b() {}\n"},
        Case{"javascript", "const o = {\n  «a() {}»,\n  b() {},\n};\n", "a",
             "const o = {\n  b() {},\n};\n"},
        Case{"javascript", "«export default function a() {}»\n", "a", ""},
        Case{"typescript", "«export const { a, b } = f();»\n", "a", "export const { b } = f();\n"},
        Case{"typescript", "«export const { a, ...b } = f();»\n", "a", "?"},
        Case{"typescript", "«export const [a, b] = f();»\n", "a", "export const [, b] = f();\n"},
        Case{"typescript", "«export const [a, b] = f();»\n", "b", "export const [a] = f();\n"},
        Case{"javascript", "if (x)\n  «function a() {}»\nrun();\n", "a", "?"},
        Case{"javascript", "run(1, «function a() {}»);\n", "a", "?"},
        Case{"javascript", "function f() { return «function a() {}»; }\n", "a", "?"}));

INSTANTIATE_TEST_SUITE_P(
    Rust, DefExtents,
    testing::Values(
        Case{
            "rust",
            "#![allow(x)]\n«/// Doc.\n#[cfg(test)]\n\n#[inline]\npub fn a() {}»\n\npub fn b() {}\n",
            "a", "#![allow(x)]\n\npub fn b() {}\n"},
        Case{"rust", "pub enum E {\n    A,\n    «#[default]\n    B»,\n    C,\n}\n", "B",
             "pub enum E {\n    A,\n    C,\n}\n"},
        Case{"rust", "struct S { «a: i32», b: i32 }\n", "a", "struct S { b: i32 }\n"},
        Case{"rust", "«#[a]\n// between\n#[b]\nstruct S;»\nstruct T;\n", "S", "struct T;\n"}));

INSTANTIATE_TEST_SUITE_P(
    Jvm, DefExtents,
    testing::Values(
        Case{"java",
             "class A {\n  «/** Doc. */\n  @Override\n  public void a() {}»\n\n  void b() {}\n}\n",
             "a", "class A {\n\n  void b() {}\n}\n"},
        Case{"java", "class A {\n  «@Id\n  int a, b;»\n}\n", "a",
             "class A {\n  @Id\n  int b;\n}\n"},
        Case{"java", "enum E { «A», B; void f() {} }\n", "A", "enum E { B; void f() {} }\n"},
        Case{"java", "enum E { A, «B»; void f() {} }\n", "B", "enum E { A; void f() {} }\n"},
        Case{"kotlin", "«/** Doc. */\n@Deprecated(\"x\")\nfun a() {}»\n\nfun b() {}\n", "a",
             "\nfun b() {}\n"},
        Case{"kotlin", "@file:JvmName(\"M\")\npackage p\n\n«@Jvm\nclass A»\nclass B\n", "A",
             "@file:JvmName(\"M\")\npackage p\n\nclass B\n"},
        Case{"scala",
             "object O {\n  «/** Doc. */\n  @tailrec\n  def a(): Int = 1»\n  def b(): Int = 2\n}\n",
             "a", "object O {\n  def b(): Int = 2\n}\n"}));

INSTANTIATE_TEST_SUITE_P(
    CFamily, DefExtents,
    testing::Values(
        Case{"cpp", "«// Doc.\ntemplate <typename T>\nT a(T v) {\n  return v;\n}»\n\nint b();\n",
             "a", "\nint b();\n"},
        Case{"cpp", "«[[nodiscard]]\nint a() { return 1; }»\nint b() { return 2; }\n", "a",
             "int b() { return 2; }\n"},
        Case{"cpp", "«template <class T> struct A { T x; };»\nstruct B {};\n", "A",
             "struct B {};\n"},
        Case{"cpp", "class A {\n  «virtual int a() const = 0;»\n  int b();\n};\n", "a",
             "class A {\n  int b();\n};\n"},
        Case{"c", "«void (*a(int))(int);»\nint b(void);\n", "a", "int b(void);\n"},
        Case{"c", "#ifdef X\nBox* (*a)(Box* from);\n«Box* b(Box* from);»\nint c;\n#endif\n", "b",
             "#ifdef X\nBox* (*a)(Box* from);\nint c;\n#endif\n"},
        Case{"c", "void f(void) {\n  «struct a { int x; }» b;\n}\n", "a", "?"},
        Case{"c", "#ifdef X\n#else\n«#define A 1\n»#define B 2\n#endif\n", "A",
             "#ifdef X\n#else\n#define B 2\n#endif\n"},
        Case{"c", "«int a, *b;»\n", "a", "int *b;\n"}, Case{"c", "«int a, *b;»\n", "b", "int a;\n"},
        Case{"c", "enum e { «A = 1», B };\n", "A", "enum e { B };\n"},
        Case{"csharp",
             "class A {\n  «/// Doc.\n  [Fact]\n  public void a() {}»\n  void b() {}\n}\n", "a",
             "class A {\n  void b() {}\n}\n"},
        Case{"csharp", "[assembly: X]\n«[Serializable]\nclass A {}»\nclass B {}\n", "A",
             "[assembly: X]\nclass B {}\n"}));

INSTANTIATE_TEST_SUITE_P(
    Others, DefExtents,
    testing::Values(
        Case{"php", "<?php\n«/** Doc. */\n#[Pure]\nfunction a() {}»\n\nfunction b() {}\n", "a",
             "<?php\n\nfunction b() {}\n"},
        Case{"swift", "«/// Doc.\n@discardableResult\nfunc a() -> Int { 1 }»\nfunc b() {}\n", "a",
             "func b() {}\n"},
        Case{"swift", "enum E {\n  «case red, green»\n}\n", "red", "enum E {\n  case green\n}\n"},
        Case{"go", "package p\n\n«// Doc.\n//\n//go:noinline\nfunc a() {}»\n\nfunc b() {}\n", "a",
             "package p\n\n\nfunc b() {}\n"},
        Case{"go", "package p\n\n«//go:embed a.txt\nvar a string»\n\nvar b int\n", "a",
             "package p\n\n\nvar b int\n"},
        Case{"go", "package p\n\nconst (\n\t«A = iota»\n\tB\n)\n", "A", "?"},
        Case{"go", "package p\n\nconst (\n\tA = iota\n\t«B»\n)\n", "B",
             "package p\n\nconst (\n\tA = iota\n)\n"},
        // `iota` counts the lines before: one less, and those after it have other values.
        Case{"go", "package p\n\nconst (\n\tA = iota\n\t«B»\n\tC\n)\n", "B", "?"},
        Case{"go", "package p\n\nconst (\n\t«A = 7»\n\tB = 1 << iota\n)\n", "A", "?"},
        Case{"go", "package p\n\nconst (\n\tA = iota\n\t«B = 7»\n\tC = 8\n\tD = iota\n)\n", "B",
             "?"},
        Case{"go", "package p\n\nconst (\n\tA = iota\n\t«B»\n\tC = 7\n\tD\n)\n", "B",
             "package p\n\nconst (\n\tA = iota\n\tC = 7\n\tD\n)\n"},
        Case{"go", "package p\n\nconst (\n\tA = 7\n\t«B»\n\tC\n)\n", "B",
             "package p\n\nconst (\n\tA = 7\n\tC\n)\n"},
        Case{"go", "package p\n\nconst (\n\tA, B = 7, 8\n\t«C, D»\n)\n", "C", "?"},
        Case{"go", "package p\n\ntype T struct {\n\t«x, y int»\n}\n", "y",
             "package p\n\ntype T struct {\n\tx int\n}\n"},
        Case{"elixir",
             "defmodule M do\n  «@doc \"one\"\n  @spec one() :: integer\n  def one, do: 1»\n\n  "
             "def two, do: 2\nend\n",
             "one", "defmodule M do\n\n  def two, do: 2\nend\n"},
        Case{"elixir",
             "defmodule M do\n  «@doc \"one\"\n  def one(0), do: 1»\n  def one(n), do: n\nend\n",
             "one", "defmodule M do\n  @doc \"one\"\n  def one(n), do: n\nend\n"},
        Case{"dart", "«/// Doc.\n@override\nint a() => 1;»\nint b() => 2;\n", "a",
             "int b() => 2;\n"},
        Case{"ruby", "class A\n  «attr_reader :a»\n  attr_reader :b\nend\n", "a",
             "class A\n  attr_reader :b\nend\n"},
        Case{"ruby", "class A\n  attr_reader «:a», :b\nend\n", "a", "?"},
        Case{"ruby", "class A\n  «private def a\n    1\n  end»\n\n  def b; end\nend\n", "a",
             "class A\n\n  def b; end\nend\n"},
        Case{"tsx", "«/** Doc. */\n@Component()\nexport class A {}»\nclass B {}\n", "A",
             "class B {}\n"},
        Case{"gdscript", "«@export\nvar a = 1»\nvar b = 2\n", "a", "var b = 2\n"},
        Case{"solidity", "contract C {\n  «/// Doc.\n  uint a;»\n  uint b;\n}\n", "a",
             "contract C {\n  uint b;\n}\n"},
        Case{"ruby", "module A\n  «class B\n    x\n  end»\nend\n", "B", "module A\nend\n"},
        Case{"dockerfile", "FROM a\n«ENV A=1»\nARG B=2\n", "A", "FROM a\nARG B=2\n"},
        Case{"dockerfile", "FROM a\nENV A=1\n«ARG B=2»\nRUN c\n", "B", "FROM a\nENV A=1\nRUN c\n"},
        Case{"html", "<div>\n  «<p id=\"a\">»b</p>\n</div>\n", "a", "?"},
        Case{"css", "#«a» { color: red; }\n", "a", "?"},
        Case{"yaml", "steps:\n  - «uses: a»\n  - uses: b\n", "uses", "?"},
        Case{"toml", "[tool]\n«a = 1»\nb = 2\n", "a", "[tool]\nb = 2\n"},
        Case{"ruby", "class A\n  «# Doc.\n  def a\n    1\n  end»\n\n  def b; end\nend\n", "a",
             "class A\n\n  def b; end\nend\n"}));

// A route is named by a string in a call: the call goes with it, if it is a statement of its own.
TEST(DefExtents, ARouteGoesWithTheStatementThatSaysIt) {
    const auto left = [](std::string_view language, std::string text) {
        const auto facts = read(language, text, extract::kNone).facts;
        const auto& kinds = facts.defs.kind;
        const auto row = std::ranges::find(kinds, extract::DefKind::route) - kinds.begin();
        EXPECT_LT(row, std::ssize(kinds)) << text;
        const auto cut = read(language, text, static_cast<std::uint32_t>(row)).extents.target.cut;
        for (auto part = cut.rbegin(); part != cut.rend(); ++part) {
            text.erase(part->begin, part->end - part->begin);
        }
        return cut.empty() ? "?" : text;
    };
    EXPECT_EQ(left("javascript", "import express from 'express';\nconst app = express();\n"
                                 "app.get('/a', (req, res) => {\n  res.end();\n});\nrun();\n"),
              "import express from 'express';\nconst app = express();\nrun();\n");
    EXPECT_EQ(left("python", "from django.urls import path\nurlpatterns = [\n    path('a/', one),\n"
                             "    path('b/', two),\n]\n"),
              "from django.urls import path\nurlpatterns = [\n    path('b/', two),\n]\n");
    EXPECT_EQ(left("python", "from flask import Flask\napp = Flask(__name__)\n\n@app.get('/a')\n"
                             "def a():\n    return 1\n"),
              "from flask import Flask\napp = Flask(__name__)\n\ndef a():\n    return 1\n");
}

// What an edit must not give to another definition, or take from it.
TEST(DefHeads, AreWhatWouldMeanAnotherDefinitionWithoutThisOne) {
    const auto of = [](std::string_view language, const std::string& text, std::string_view name) {
        const auto [facts, extents] = read(language, text, extract::kNone);
        EXPECT_EQ(extents.heads.size(), facts.defs.size());
        std::string out;
        for (const auto& head : extents.heads[row_of(facts, name)]) {
            out += text.substr(head.at.begin, head.at.end - head.at.begin) + "|";
        }
        return out;
    };
    const std::string python = "@a\n@b(1)\nclass C:\n    @d\n    def f(self): pass\n\n"
                               "    def g(self): pass\n";
    EXPECT_EQ(of("python", python, "C"), "@a|@b(1)|");
    EXPECT_EQ(of("python", python, "f"), "@d|");
    EXPECT_EQ(of("python", python, "g"), "");
    const std::string rust =
        "/// Doc.\n#[a]\n#[b]\nstruct S {\n    #[c]\n    x: i32,\n    y: i32,\n}\n";
    EXPECT_EQ(of("rust", rust, "S"), "/// Doc.|#[a]|#[b]|");
    EXPECT_EQ(of("rust", rust, "x"), "#[c]|");
    EXPECT_EQ(of("rust", rust, "y"), "");
    // C#'s are written in the definition.
    const std::string csharp = "[A] [B(1)]\nclass C {\n  [D] int x, y;\n  void f() {}\n}\n";
    for (const std::string_view name : {"C", "x", "y", "f"}) {
        EXPECT_EQ(of("csharp", csharp, name), "") << name;
    }
}

} // namespace
