// The lines a proven edge names: those that prove it. In one function `a.go()` may be the method
// asked about, `b.go()` another class's and `x.go()` anybody's, and an agent opens what is named.
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/read_places.hpp"
#include "engine/index/use_lines.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Lines = std::vector<std::uint32_t>;

class UseLines : public NameUses {
protected:
    indexer::UseLines use(const std::string& user, const std::string& used) const {
        indexer::UseEdge edge{node(user), node(used), indexer::EdgeProof::guess};
        for (const auto& e : snap_->graph().out(edge.user)) {
            edge.proof =
                e.node == edge.used ? std::max(edge.proof, indexer::proof_of(e)) : edge.proof;
        }
        return indexer::use_lines(*snap_, std::span(&edge, 1), {.root = repo()}).front();
    }

    Lines lines(const std::string& user, const std::string& used) const {
        return use(user, used).lines;
    }
};

TEST_F(UseLines, OnlyWhatIsProvenIsNamedBesideAnyOther) {
    load({{"m.py", "class Kind:\n    def go(self):\n        pass\n\n\n"
                   "class Other:\n    def go(self):\n        pass\n\n\n"
                   "def two(x):\n    a = Kind()\n    b = Other()\n    a.go()\n    b.go()\n"
                   "    x.go()\n"},
          {"m.php", "<?php\nclass Bin { function put() {} }\nclass Lid { function put() {} }\n"
                    "function both($x) {\n  $a = new Bin();\n  $b = new Lid();\n  $a->put();\n"
                    "  $b->put();\n  $x->put();\n}\n"},
          {"m.ts",
           "class Row { cut() {} }\nclass Col { cut() {} }\n"
           "function all(x: any, a: Row, b: Col) {\n  a.cut();\n  b.cut();\n  x.cut();\n}\n"}});
    EXPECT_EQ(lines("m.py:two", "m.py:Kind.go"), Lines{14});
    EXPECT_EQ(lines("m.py:two", "m.py:Other.go"), Lines{15});
    EXPECT_EQ(lines("m.php:both", "m.php:Bin::put"), Lines{7});
    EXPECT_EQ(lines("m.php:both", "m.php:Lid::put"), Lines{8});
    EXPECT_EQ(lines("m.ts:all", "m.ts:Row.cut"), Lines{4});
    EXPECT_EQ(lines("m.ts:all", "m.ts:Col.cut"), Lines{5});
    EXPECT_EQ(use("m.py:two", "m.py:Kind.go").open, Lines{16}) << "may be of either";
}

// Django's managers: `User.objects` and `Kind.objects` in one test.
TEST_F(UseLines, AClassAskedByItsNameIsNoOther) {
    load({{"m.py", "class User:\n    pass\n\n\nclass Kind:\n    objects = 1\n\n\n"
                   "class Other:\n    objects = 2\n\n\n"
                   "def make(x):\n    User.objects.create()\n    Kind.objects.create()\n"
                   "    x.objects.create()\n    Other.objects.create()\n"}});
    EXPECT_EQ(lines("m.py:make", "m.py:Kind.objects"), Lines{15});
    EXPECT_EQ(lines("m.py:make", "m.py:Other.objects"), Lines{17});

    load({{"m.ts", "namespace Open { export const ID = 'o'; }\n"
                   "namespace Close { export const ID = 'c'; }\n"
                   "function f(m: any) {\n  use(Open.ID);\n  use(Close.ID);\n  use(m.ID);\n}\n"}});
    EXPECT_EQ(lines("m.ts:f", "m.ts:Open.ID"), Lines{4});
    EXPECT_EQ(lines("m.ts:f", "m.ts:Close.ID"), Lines{5});
}

TEST_F(UseLines, ALineThatIsProvenIsNotInDoubtToo) {
    load({{"m.ts", "class Row { cut() {} }\nclass Col { cut() {} }\n"
                   "function all(x: any, a: Row) {\n  a.cut(); x.cut();\n  x.cut();\n}\n"}});
    const auto told = use("m.ts:all", "m.ts:Row.cut");
    EXPECT_EQ(told.lines, Lines{4});
    EXPECT_EQ(told.open, Lines{5});
}

// Of what is not called by its own name the lines are told apart the same way.
TEST_F(UseLines, AConstructorIsRunWhereItsOwnClassIsMade) {
    load({{"one.py", "class Till:\n    def __init__(self, a): pass\n"},
          {"two.py", "class Till:\n    def __init__(self): pass\n"},
          {"use.py", "import one\nimport two\n\n\n"
                     "def both(x):\n    two.Till()\n    one.Till(1)\n    x.Till()\n"}});
    const auto told = use("use.py:both", "one.py:Till.__init__");
    EXPECT_EQ(told.lines, Lines{7});
    EXPECT_EQ(told.open, Lines{8}) << "may be of either";
}

// The import of the other one's `run` was named as where `f` calls this one.
TEST_F(UseLines, AnImportOfAnotherIsNoUse) {
    load({{"a.ts", "export function run() {}\n"},
          {"b.ts", "export function run() {}\n"},
          {"use.ts", "import { run as go } from './a';\nimport { run } from './b';\n"
                     "export function f() {\n  go();\n}\n"}});
    const auto told = use("use.ts:f", "a.ts:run");
    EXPECT_EQ(told.lines, Lines{4});
    EXPECT_EQ(told.open, Lines{});
}

// VS Code's tests: one callback has a `test` of its own, and the test runner's is called around it.
TEST_F(UseLines, WhatACallbackHasForItselfIsUsedInItAlone) {
    load({{"m.ts", "import { x } from './x';\n"
                   "test('a', () => {\n  const test = (n: number) => n;\n  test(1);\n});\n"
                   "test('b', () => {});\n"},
          {"own.ts", "import { x } from './x';\n"
                     "(async function ring() {\n  ring();\n})();\nring();\n"}});
    EXPECT_EQ(listed("m.ts:test"), std::set<std::string>{"m.ts:4"});
    EXPECT_EQ(listed("own.ts:ring"), std::set<std::string>{"own.ts:3"});
}

// Nothing says which of the lines it is: all that it may be are told.
TEST_F(UseLines, WhereNoneIsProvenAllThatMayBeAreNamed) {
    load({{"only.py", "class Kind:\n    def go_far(self):\n        pass\n"},
          {"use.py", "def two(x, y):\n    x.go_far()\n    y.go_far()\n"}});
    EXPECT_EQ(lines("use.py:two", "only.py:Kind.go_far"), (Lines{2, 3}));
}

// ripgrep's GlobSet: each function that had a line in doubt parsed all of its file again.
TEST_F(UseLines, AFileIsParsedOnceForAllThatUseASymbolInIt) {
    std::string code = "class Kind:\n    def go(self):\n        pass\n\n\n"
                       "class Other:\n    def go(self):\n        pass\n\n\n";
    constexpr std::uint32_t users = 6;
    for (std::uint32_t i = 0; i < users; ++i) {
        code += "def use_" + std::to_string(i) + "(x):\n    a = Kind()\n    a.go()\n    x.go()\n";
    }
    load({{"m.py", code},
          {"n.py", "from m import Kind\n\n\ndef far(x):\n    b = Kind()\n"
                   "    b.go()\n    x.go()\n"}});
    std::vector<indexer::UseEdge> edges;
    for (const char* used : {"m.py:Kind.go", "m.py:Other.go"}) {
        for (const auto& e : snap_->graph().in(node(used))) {
            if (indexer::is_dependency(e.kind)) {
                edges.push_back({e.node, node(used), indexer::proof_of(e)});
            }
        }
    }
    ASSERT_GE(edges.size(), 2 * (users + 1));
    const auto before = snap_->read_places().parses();
    const auto all = indexer::use_lines(*snap_, edges, {.root = repo()});
    EXPECT_EQ(snap_->read_places().parses() - before, 2U) << "m.py and n.py";
    ASSERT_EQ(all.size(), edges.size());
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto one = indexer::use_lines(*snap_, std::span(&edges[i], 1), {.root = repo()});
        EXPECT_EQ(all[i].lines, one.front().lines) << i;
        EXPECT_EQ(all[i].open, one.front().open) << i;
        EXPECT_FALSE(all[i].lines.empty()) << i;
    }
}

// The list of uses says the same of each place.
TEST_F(UseLines, AListOfUsesTellsTheSameApart) {
    load({{"m.py", "class Kind:\n    def go(self):\n        pass\n\n\n"
                   "class Other:\n    def go(self):\n        pass\n\n\n"
                   "def two(x):\n    a = Kind()\n    b = Other()\n    a.go()\n    b.go()\n"
                   "    x.go()\n"}});
    std::vector<std::pair<std::uint32_t, bool>> told;
    for (const auto& site :
         indexer::settled_sites(*snap_, node("m.py:Kind.go"), {.root = repo()}, false)) {
        told.emplace_back(site.line + 1, site.certain);
    }
    EXPECT_EQ(told, (std::vector<std::pair<std::uint32_t, bool>>{{14, true}, {16, false}}));
}

} // namespace
} // namespace ulsp::test
