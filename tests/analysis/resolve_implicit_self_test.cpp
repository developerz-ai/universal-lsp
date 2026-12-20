// A bare name reaches a member of its class only where the language has an
// implicit receiver (`receivers.implicit_self`), and a write to a local is the
// local's: neither may become a certain edge to a field or an outer name.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

std::vector<std::string> edges(const std::string& path, const std::string& text) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{path, text}});
    return g.dump_edges();
}

/// The edges of `path` that end on `target`, `contains` left out.
std::vector<std::string> into(const std::string& path, const std::string& text,
                              const std::string& target) {
    std::vector<std::string> out;
    for (const auto& e : edges(path, text)) {
        if (e.ends_with("-> " + path + ":" + target) && e.find("-contains[") == std::string::npos) {
            out.push_back(e);
        }
    }
    return out;
}

using Lines = std::vector<std::string>;

template <class Case>
std::string by_extension(const testing::TestParamInfo<Case>& p) {
    const std::string path = p.param.path;
    return path.substr(path.find('.') + 1);
}

// hono v4.6.14, the four certain edges SCIP proved wrong (issue #387).
class ScriptMembers : public testing::TestWithParam<std::string> {};

TEST_P(ScriptMembers, ALocalIsNotTheFieldOfItsName) {
    const auto path = "a." + GetParam();
    // src/router/linear-router/router.ts: `let name` in a method.
    const std::string router = "class R {\n  name = 'r'\n  match(p) {\n    let name = p.slice(2)\n"
                               "    if (name.charCodeAt(0)) { name = name.slice(1) }\n  }\n}\n";
    EXPECT_EQ(into(path, router, "R.name"), Lines{});
    // src/jsx/base.ts: an arrow's parameter `key`.
    const std::string node = "class N {\n  key = ''\n  render(m) {\n"
                             "    const f = (key) => g(key)\n    return f\n  }\n}\n";
    EXPECT_EQ(into(path, node, "N.key"), Lines{});
}

TEST_P(ScriptMembers, ABareNameIsNeverAMemberOfItsClass) {
    const auto path = "a." + GetParam();
    // src/client/client.ts: the global `fetch` inside the field `fetch`.
    EXPECT_EQ(
        into(path, "class C {\n  fetch = async (u) => {\n    return fetch(u)\n  }\n}\n", "C.fetch"),
        Lines{});
    EXPECT_EQ(into(path,
                   "class Box {\n  count = 0\n  helper() {}\n  use() { helper(); count }\n}\n",
                   "Box.helper"),
              Lines{});
    EXPECT_EQ(into(path, "class Box {\n  count = 0\n  use() { return count }\n}\n", "Box.count"),
              Lines{});
    // Through `this` it is the member.
    EXPECT_EQ(
        into(path, "class Box {\n  helper() {}\n  use() { this.helper() }\n}\n", "Box.helper"),
        Lines{"a." + GetParam() + ":Box.use -calls[resolved]-> a." + GetParam() + ":Box.helper"});
}

INSTANTIATE_TEST_SUITE_P(Scripts, ScriptMembers, testing::Values("js", "ts", "tsx"),
                         [](const auto& param) { return param.param; });

TEST(ScriptMembers, ATypeQueryNamesTheGlobalNotTheProperty) {
    // src/client/types.ts: `fetch?: typeof fetch`.
    EXPECT_EQ(into("a.ts", "interface O {\n  fetch?: typeof fetch\n}\n", "O.fetch"), Lines{});
}

struct Shape {
    const char* path;
    const char* text;
    const char* owner; // the class whose `helper` a bare call names
};

void PrintTo(const Shape& s, std::ostream* os) {
    *os << s.path;
}

std::string bare_call(const Shape& s) {
    const std::string path = s.path;
    const std::string owner = s.owner;
    const auto e = into(path, s.text, owner + "helper");
    return e.empty() ? "" : e.front();
}

// Languages whose bare `helper()` in a method is `this.helper()`.
class ImplicitSelf : public testing::TestWithParam<Shape> {};

TEST_P(ImplicitSelf, ABareCallReachesTheClassMethod) {
    const auto& s = GetParam();
    const std::string path = s.path;
    // Dart's method bodies are not inside its method rows: the class calls.
    EXPECT_TRUE(bare_call(s).ends_with(" -calls[resolved]-> " + path + ":" + s.owner + "helper"))
        << bare_call(s);
}

INSTANTIATE_TEST_SUITE_P(
    Languages, ImplicitSelf,
    testing::Values(
        Shape{"a.java", "class Box { void helper() {} void use() { helper(); } }\n", "Box."},
        Shape{"a.cs", "class Box { void helper() {} void use() { helper(); } }\n", "Box."},
        Shape{"a.cpp", "struct Box { void helper() {} void use() { helper(); } };\n", "Box::"},
        Shape{"a.kt", "class Box {\n  fun helper() {}\n  fun use() { helper() }\n}\n", "Box."},
        Shape{"a.swift", "class Box {\n  func helper() {}\n  func use() { helper() }\n}\n", "Box."},
        Shape{"a.scala",
              "class Box {\n  def helper(): Unit = {}\n  def use(): Unit = { helper() }\n}\n",
              "Box."},
        Shape{"a.rb", "class Box\n  def helper; end\n  def use\n    helper\n  end\nend\n", "Box::"},
        Shape{"a.dart", "class Box { void helper() {} void use() { helper(); } }\n", "Box."},
        Shape{
            "a.sol",
            "contract Box { function helper() internal {} function use() public { helper(); } }\n",
            "Box."},
        Shape{"a.gd", "class Box:\n\tfunc helper():\n\t\tpass\n\tfunc use():\n\t\thelper()\n",
              "Box."},
        Shape{
            "a.zig",
            "const Box = struct {\n    fn helper() void {}\n    fn use() void { helper(); }\n};\n",
            "Box."}),
    by_extension<Shape>);

// Languages where a method is reached through its receiver only.
class NoImplicitSelf : public testing::TestWithParam<Shape> {};

TEST_P(NoImplicitSelf, ABareCallIsNotTheClassMethod) {
    EXPECT_EQ(bare_call(GetParam()), "");
}

INSTANTIATE_TEST_SUITE_P(
    Languages, NoImplicitSelf,
    testing::Values(
        Shape{"a.py",
              "class Box:\n    def helper(self): pass\n    def use(self):\n        helper()\n",
              "Box."},
        Shape{"a.php", "<?php class Box { function helper() {} function use() { helper(); } }\n",
              "Box::"},
        Shape{"a.m", "@implementation Box\n- (void)helper {}\n- (void)use { helper(); }\n@end\n",
              "Box."},
        Shape{"a.ps1", "class Box {\n  [void] helper() {}\n  [void] use() { helper }\n}\n", "Box."},
        Shape{"a.clj", "(defrecord Box [] P (helper [this] 1) (use [this] (helper this)))\n",
              "Box."},
        Shape{"a.lua",
              "local Box = {}\nfunction Box:helper() end\nfunction Box:use() helper() end\n",
              "Box:"},
        Shape{"a.go",
              "package p\ntype Box struct{}\nfunc (b *Box) helper() {}\nfunc (b *Box) use() { "
              "helper() }\n",
              "Box."}),
    by_extension<Shape>);

// A write to a local is the local's, never a certain edge to the outer name it hides.
struct Write {
    const char* path;
    const char* hidden; // the outer name is written by nothing
    const char* seen;   // the outer name is written by `use`
    const char* target;
};

void PrintTo(const Write& w, std::ostream* os) {
    *os << w.path;
}

class LocalWrites : public testing::TestWithParam<Write> {};

TEST_P(LocalWrites, HideTheOuterName) {
    const auto& w = GetParam();
    EXPECT_EQ(into(w.path, w.hidden, w.target), Lines{});
    const auto seen = into(w.path, w.seen, w.target);
    EXPECT_TRUE(std::ranges::any_of(seen, [](const std::string& e) {
        return e.find("-writes[resolved]->") != std::string::npos;
    })) << w.seen;
}

INSTANTIATE_TEST_SUITE_P(
    Languages, LocalWrites,
    testing::Values(
        Write{"a.ts", "var count = 0\nfunction use() { let count = 1; count = 2 }\n",
              "var count = 0\nfunction use() { count = 2 }\n", "count"},
        Write{"a.js", "var count = 0\nfunction use() { let count = 1; count = 2 }\n",
              "var count = 0\nfunction use() { count = 2 }\n", "count"},
        Write{"a.tsx", "var count = 0\nfunction use() { let count = 1; count = 2 }\n",
              "var count = 0\nfunction use() { count = 2 }\n", "count"},
        Write{"a.lua", "count = 0\nfunction use()\n  local count = 1\n  count = 2\nend\n",
              "count = 0\nfunction use()\n  count = 2\nend\n", "count"},
        Write{"a.go", "package p\nvar count = 0\nfunc use() { count := 1; count = 2; _ = count }\n",
              "package p\nvar count = 0\nfunc use() { count = 2 }\n", "count"},
        Write{"a.c", "int count = 0;\nvoid use(void) { int count = 1; count = 2; }\n",
              "int count = 0;\nvoid use(void) { count = 2; }\n", "count"},
        Write{"a.java", "class Box { int count; void use() { int count = 1; count = 2; } }\n",
              "class Box { int count; void use() { count = 2; } }\n", "Box.count"},
        Write{"a.kt", "class Box {\n  var count = 0\n  fun use() { var count = 1; count = 2 }\n}\n",
              "class Box {\n  var count = 0\n  fun use() { count = 2 }\n}\n", "Box.count"},
        Write{"a.swift",
              "class Box {\n  var count = 0\n  func use() { var count = 1; count = 2 }\n}\n",
              "class Box {\n  var count = 0\n  func use() { count = 2 }\n}\n", "Box.count"}),
    by_extension<Write>);

TEST(LocalWrites, RustNeverWritesForCertain) {
    // Rust runs no locals walk: `count` may be a `let mut` or the `static mut`.
    for (const char* text :
         {"static mut count: i32 = 0;\nfn use_it() { let mut count = 1; count = 2; }\n",
          "static mut count: i32 = 0;\nfn use_it() { count = 2; }\n"}) {
        EXPECT_EQ(into("a.rs", text, "count"),
                  Lines{"a.rs:use_it -writes_candidate[heuristic of 1]-> a.rs:count"})
            << text;
    }
}

TEST(LocalWrites, PythonAssignsALocal) {
    EXPECT_EQ(into("a.py", "count = 0\ndef use():\n    count = 2\n    return count\n", "count"),
              Lines{});
    // Known gap, the safe side of it: `global` is not modelled, so this write to
    // the module's `count` draws no edge rather than a guessed one.
    EXPECT_EQ(into("a.py", "count = 0\ndef use():\n    global count\n    count = 2\n", "count"),
              Lines{});
}

} // namespace
