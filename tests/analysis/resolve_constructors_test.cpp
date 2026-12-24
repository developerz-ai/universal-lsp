// The constructors run from another one, or from a class's head: `super(1)`, C#'s
// `: base(1)`, `class Sub : Base(1)`, `: this()`; and with no word said.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;
using Calls = std::vector<std::string>;

/// What the definitions that start on line `line` of `path` call, sorted: `2 Base.Base` for
/// the one on line 2, `? 2 Base.Base` when it is a candidate; of another file `b.ts:2 ...`.
Calls calls(const graph::CodeGraph& g, const std::string& path, std::uint32_t line) {
    const auto& r = g.resolver();
    const auto file = r.find(path);
    Calls out;
    if (!file) {
        ADD_FAILURE() << "no file " << path;
        return out;
    }
    const auto& facts = r.surface(*file);
    for (const auto& e : r.edges(*file)) {
        if (!graph::is_call(e.kind) || e.from_def == extract::kNone ||
            facts.defs.name_range[e.from_def].start_line + 1 != line) {
            continue;
        }
        const auto& there = r.surface(e.to.file);
        out.push_back((e.candidates == 0 ? "" : "? ") +
                      (e.to.file == *file ? "" : std::string(r.path(e.to.file)) + ":") +
                      std::to_string(there.defs.name_range[e.to.def].start_line + 1) + " " +
                      std::string(there.str(there.defs.qualified_name[e.to.def])));
    }
    std::ranges::sort(out);
    return out;
}

Calls calls(const Files& files, const std::string& path, std::uint32_t line) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return calls(g, path, line);
}

// Draft 06: `relations Base.Base` said "none found in the indexed files".
TEST(ResolveConstructors, AJavaConstructorRunsItsBases) {
    const Files files{{"A.java", "class Base {\n"
                                 "    Base(int x) {}\n"
                                 "}\n"
                                 "class Child extends Base {\n"
                                 "    Child() { super(1); }\n"
                                 "    Child(int y) { this(); }\n"
                                 "}\n"}};
    EXPECT_EQ(calls(files, "A.java", 5), Calls{"2 Base.Base"});
    EXPECT_EQ(calls(files, "A.java", 6), Calls{"5 Child.Child"});
}

TEST(ResolveConstructors, ACSharpConstructorRunsItsBases) {
    const Files files{{"A.cs", "class Base {\n"
                               "    public Base(int x) {}\n"
                               "    static Base() {}\n" // called by nobody
                               "}\n"
                               "class Child : Base {\n"
                               "    public Child() : base(1) {}\n"
                               "    public Child(int y) : this() {}\n"
                               "}\n"}};
    EXPECT_EQ(calls(files, "A.cs", 6), Calls{"2 Base.Base"});
    EXPECT_EQ(calls(files, "A.cs", 7), Calls{"6 Child.Child"});
}

TEST(ResolveConstructors, OneInAnotherFileIsFound) {
    EXPECT_EQ(calls({{"shop/Base.java", "package shop;\npublic class Base { Base(int x) {} }\n"},
                     {"shop/Child.java",
                      "package shop;\nclass Child extends Base {\n    Child() { super(1); }\n}\n"}},
                    "shop/Child.java", 3),
              Calls{"shop/Base.java:2 Base.Base"});
    EXPECT_EQ(calls({{"base.ts", "export class Base { constructor(x: number) {} }\n"},
                     {"child.ts", "import { Base } from './base';\n"
                                  "export class Child extends Base {\n"
                                  "  constructor() { super(1); }\n}\n"}},
                    "child.ts", 3),
              Calls{"base.ts:1 Base.constructor"});
}

TEST(ResolveConstructors, EveryLanguageWithAWordForItHasTheEdge) {
    const std::string script = "class Base { constructor(x) { this.x = x; } }\n"
                               "class Child extends Base { constructor() { super(1); } }\n";
    for (const std::string path : {"a.js", "a.jsx"}) {
        EXPECT_EQ(calls({{path, script}}, path, 2), Calls{"1 Base.constructor"}) << path;
    }
    const std::string typed = "class Base { constructor(x: number) {} }\n"
                              "class Child extends Base { constructor() { super(1); } }\n";
    for (const std::string path : {"a.ts", "a.tsx"}) {
        EXPECT_EQ(calls({{path, typed}}, path, 2), Calls{"1 Base.constructor"}) << path;
    }
    const Files kotlin{{"A.kt", "open class Base { constructor(x: Int) {} }\n"
                                "class Child : Base {\n"
                                "    constructor() : super(1) {}\n"
                                "    constructor(y: Int) : this() {}\n"
                                "}\n"}};
    EXPECT_EQ(calls(kotlin, "A.kt", 3), Calls{"1 Base.constructor"});
    EXPECT_EQ(calls(kotlin, "A.kt", 4), Calls{"3 Child.constructor"});
    const Files dart{{"a.dart", "class Base { Base(int x); }\n"
                                "class Child extends Base {\n"
                                "  Child() : super(1);\n"
                                "  Child.two() : this();\n"
                                "}\n"}};
    EXPECT_EQ(calls(dart, "a.dart", 3), Calls{"1 Base.Base"});
    EXPECT_EQ(calls(dart, "a.dart", 4), Calls{"3 Child.Child"});
}

TEST(ResolveConstructors, TheNumberOfArgumentsTellsOverloadsApart) {
    const Files java{{"A.java",
                      "class Base {\n"
                      "    Base() {}\n"
                      "    Base(int x) {}\n"
                      "    Base(int x, String... rest) {}\n"
                      "}\n"
                      "class One extends Base { One() { super(); } }\n"
                      "class Two extends Base { Two() { super(1); } }\n"
                      "class More extends Base { More() { super(1, \"a\", \"b\"); } }\n"}};
    EXPECT_EQ(calls(java, "A.java", 6), Calls{"2 Base.Base"});
    // One argument fits the second and, with no rest, the third.
    EXPECT_EQ(calls(java, "A.java", 7), (Calls{"? 3 Base.Base", "? 4 Base.Base"}));
    EXPECT_EQ(calls(java, "A.java", 8), Calls{"4 Base.Base"});
    const Files csharp{{"A.cs", "class Base {\n"
                                "    public Base() {}\n"
                                "    public Base(int x, int y = 2) {}\n"
                                "    public Base(int x, int y, params int[] rest) {}\n"
                                "}\n"
                                "class One : Base { public One() : base(1) {} }\n"
                                "class Many : Base { public Many() : base(1, 2, 3) {} }\n"}};
    EXPECT_EQ(calls(csharp, "A.cs", 6), Calls{"3 Base.Base"});
    EXPECT_EQ(calls(csharp, "A.cs", 7), Calls{"4 Base.Base"});
    const Files kotlin{{"A.kt", "open class Base {\n"
                                "    constructor(x: Int, y: Int = 2) {}\n"
                                "    constructor(x: Int, y: Int, vararg z: Int) {}\n"
                                "}\n"
                                "class One : Base { constructor() : super(1) {} }\n"
                                "class Many : Base { constructor() : super(1, 2, 3) {} }\n"}};
    EXPECT_EQ(calls(kotlin, "A.kt", 5), Calls{"2 Base.constructor"});
    EXPECT_EQ(calls(kotlin, "A.kt", 6), Calls{"3 Base.constructor"});
}

// Two that take as many are told apart by the types, which are not read: both may be it.
TEST(ResolveConstructors, OverloadsOfOneArityStayCandidates) {
    EXPECT_EQ(calls({{"A.java", "class Base {\n    Base(int x) {}\n    Base(String s) {}\n}\n"
                                "class Child extends Base { Child() { super(1); } }\n"}},
                    "A.java", 5),
              (Calls{"? 2 Base.Base", "? 3 Base.Base"}));
    EXPECT_EQ(calls({{"A.kt", "open class Base {\n    constructor(vararg x: Int) {}\n"
                              "    constructor(a: String) {}\n}\n"
                              "class Child : Base { constructor(v: IntArray) : super(*v) {} }\n"}},
                    "A.kt", 5),
              (Calls{"? 2 Base.constructor", "? 3 Base.constructor"}));
}

// Kotlin gives `*v` to a `vararg` alone: two parameters that need a value each cannot be meant.
TEST(ResolveConstructors, ASpreadArgumentIsAVarargs) {
    const auto base = [](const std::string& other, const std::string& passed) {
        return calls(
            {{"A.kt", "open class Base {\n    constructor(vararg x: Int) {}\n    " + other +
                          " {}\n}\nclass Child : Base { constructor(v: IntArray) : super(" +
                          passed + ") {} }\n"}},
            "A.kt", 5);
    };
    EXPECT_EQ(base("constructor(a: Int, b: String)", "*v"), Calls{"2 Base.constructor"});
    EXPECT_EQ(base("constructor(a: Int, b: String, c: Int)", "1, *v"), Calls{"2 Base.constructor"});
    EXPECT_EQ(base("constructor(a: Int, vararg b: Int)", "1, *v"),
              (Calls{"? 2 Base.constructor", "? 3 Base.constructor"}));
}

// The class between them declares none: what it has runs its own base's.
TEST(ResolveConstructors, AClassThatDeclaresNoneHandsOn) {
    EXPECT_EQ(calls({{"a.js", "class Root { constructor(x) {} }\n"
                              "class Mid extends Root {}\n"
                              "class Leaf extends Mid { constructor() { super(1); } }\n"}},
                    "a.js", 3),
              Calls{"1 Root.constructor"});
    EXPECT_EQ(calls({{"A.java", "class Root {\n    Root() {}\n    Root(int x) {}\n}\n"
                                "class Mid extends Root {}\n"
                                "class Leaf extends Mid { Leaf() { super(); } }\n"}},
                    "A.java", 6),
              Calls{"2 Root.Root"});
    // Two that inherit each other end the search.
    EXPECT_EQ(calls({{"A.java", "class A extends B {}\nclass B extends A {}\n"
                                "class C extends A { C() { super(); } }\n"}},
                    "A.java", 3),
              Calls{});
}

// In Java, C# and Kotlin a constructor that names none runs its base's all the same.
TEST(ResolveConstructors, OneThatSaysNothingRunsItsBases) {
    EXPECT_EQ(calls({{"A.java", "class Base {\n    Base() {}\n    Base(int x) {}\n}\n"
                                "class Child extends Base { Child(int y) { int z = y; } }\n"}},
                    "A.java", 5),
              Calls{"2 Base.Base"});
    EXPECT_EQ(calls({{"A.cs", "class Base { public Base() {} }\n"
                              "class Child : Base { public Child(int y) {} }\n"}},
                    "A.cs", 2),
              Calls{"1 Base.Base"});
    EXPECT_EQ(calls({{"A.kt", "open class Base { constructor() {} }\n"
                              "class Child : Base { constructor(y: Int) {} }\n"}},
                    "A.kt", 2),
              Calls{"1 Base.constructor"});
    // Its base declares none, or it has no base: nothing to name.
    const Files plain{{"A.java", "class Base {}\ninterface I {}\n"
                                 "class Child extends Base implements I { Child() {} }\n"
                                 "class Free implements I { Free() {} }\n"}};
    EXPECT_EQ(calls(plain, "A.java", 3), Calls{});
    EXPECT_EQ(calls(plain, "A.java", 4), Calls{});
}

// `RED(1)` runs the enum's constructor.
TEST(ResolveConstructors, AJavaEnumsConstantRunsItsConstructor) {
    const Files files{{"Color.java", "enum Color {\n"
                                     "    RED(1),\n"
                                     "    BLUE,\n"
                                     "    GREEN(1) { };\n"
                                     "    Color() {}\n"
                                     "    Color(int v) {}\n"
                                     "}\n"
                                     "enum Plain { A, B }\n"}};
    EXPECT_EQ(calls(files, "Color.java", 2), Calls{"6 Color.Color"});
    EXPECT_EQ(calls(files, "Color.java", 3), Calls{"5 Color.Color"});
    EXPECT_EQ(calls(files, "Color.java", 4), Calls{"6 Color.Color"});
    EXPECT_EQ(calls(files, "Color.java", 8), Calls{});
}

// A class's head runs a declared constructor of the base; where the base has one in its own
// head, which is no definition, `extends` has said it.
TEST(ResolveConstructors, AClassHeadRunsItsBases) {
    const Files kotlin{{"A.kt", "open class Base { constructor(x: Int) {} }\n"
                                "class Sub : Base(1)\n"
                                "object One : Base(1)\n"
                                "open class Item(val id: Int)\n"
                                "class Plain : Item(1)\n"}};
    EXPECT_EQ(calls(kotlin, "A.kt", 2), Calls{"1 Base.constructor"});
    EXPECT_EQ(calls(kotlin, "A.kt", 3), Calls{"1 Base.constructor"});
    EXPECT_EQ(calls(kotlin, "A.kt", 5), Calls{});
    const Files csharp{{"A.cs", "class Base { public Base(int x) {} }\n"
                                "class Sub(int x) : Base(x) { }\n"
                                "record Root { public Root(int x) {} }\n"
                                "record Leaf(int X) : Root(X);\n"}};
    EXPECT_EQ(calls(csharp, "A.cs", 2), Calls{"1 Base.Base"});
    EXPECT_EQ(calls(csharp, "A.cs", 4), Calls{"3 Root.Root"});
}

// The one a head declares is no definition: the class stands for it, and one that is
// written out is not taken for it.
TEST(ResolveConstructors, TheOneOfAHeadIsTheClass) {
    const Files kotlin{{"A.kt", "open class Item(val id: Int) {\n"
                                "    constructor() : this(0)\n"
                                "}\n"
                                "class Sub : Item { constructor() : super(2) }\n"
                                "class Two : Item { constructor() : super() }\n"}};
    EXPECT_EQ(calls(kotlin, "A.kt", 2), Calls{"1 Item"});
    EXPECT_EQ(calls(kotlin, "A.kt", 4), Calls{"1 Item"});
    EXPECT_EQ(calls(kotlin, "A.kt", 5), Calls{"2 Item.constructor"});
    EXPECT_EQ(
        calls({{"A.cs", "record Item(int Id) {\n    public Item() : this(0) {}\n}\n"}}, "A.cs", 2),
        Calls{"1 Item"});
    EXPECT_EQ(
        calls({{"A.java", "record Item(int id) {\n    Item() { this(0); }\n}\n"}}, "A.java", 2),
        Calls{"1 Item"});
    EXPECT_EQ(calls({{"A.java", "record Pair(int a, int b) {\n    Pair { }\n"
                                "    Pair() { this(0, 1); }\n}\n"}},
                    "A.java", 3),
              Calls{"2 Pair.Pair"});
}

// Counter-examples: what no text proves has no certain edge.
TEST(ResolveConstructors, ABaseThatIsNotProvenGivesNoCertainEdge) {
    // The base is outside the workspace; the interface beside it has no constructor.
    EXPECT_EQ(calls({{"A.java", "import lib.Base;\ninterface I {}\n"
                                "class Child extends Base implements I { Child() { super(1); } }\n"
                                "class Other { Other(int x) {} }\n"}},
                    "A.java", 3),
              Calls{});
    // TypeScript: a class implemented is no base, whatever the one extended is.
    EXPECT_EQ(calls({{"a.ts", "import { Base } from 'lib';\n"
                              "class Shape { constructor(x: number) {} }\n"
                              "class Child extends Base implements Shape {\n"
                              "  constructor() { super(1); }\n}\n"}},
                    "a.ts", 4),
              Calls{});
    // A class with no name is no definition: its `super` is not the class's around it.
    EXPECT_EQ(calls({{"a.ts", "class Base { constructor(x: number) {} }\n"
                              "class Outer extends Base {\n  make() {\n"
                              "    return class extends Map {\n"
                              "      constructor() { super(); }\n    };\n  }\n}\n"}},
                    "a.ts", 5),
              Calls{});
}

// A constructor written later gets its callers, in the files that were there.
TEST(ResolveConstructors, OneAddedLaterIsFound) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"shop/Base.java", "package shop;\nclass Base { }\n"},
                   {"shop/Child.java",
                    "package shop;\nclass Child extends Base { Child() { super(1); } }\n"}});
    EXPECT_EQ(calls(g, "shop/Child.java", 2), Calls{});
    test::feed(g, "shop/Base.java", "package shop;\nclass Base { Base(int x) { } }\n");
    g.settle();
    EXPECT_EQ(calls(g, "shop/Child.java", 2), Calls{"shop/Base.java:2 Base.Base"});
}

} // namespace
