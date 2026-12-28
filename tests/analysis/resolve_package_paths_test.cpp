// A type named in full, `p1.Base`, `p1.Outer.Inner`, and what stands behind it: the path says
// which package it is of, so the edge is proven, and one of a package that is not here is none.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

struct Paths {
    std::string what;
    Files files;
    std::string from;               // the file whose edges are asked
    std::vector<std::string> edges; // all of them but `contains` and `imports`, sorted
};

void PrintTo(const Paths& p, std::ostream* out) {
    *out << p.what;
}

std::vector<std::string> edges_of(const graph::CodeGraph& g, const std::string& file) {
    std::vector<std::string> out;
    for (const auto& e : g.dump_edges()) {
        if ((e.starts_with(file + ":") || e.starts_with(file + " ")) &&
            e.find(" -contains[") == std::string::npos &&
            e.find(" -imports[") == std::string::npos) {
            out.push_back(e);
        }
    }
    std::ranges::sort(out);
    return out;
}

class PackagePaths : public ::testing::TestWithParam<Paths> {};

TEST_P(PackagePaths, NameOneType) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin(), test::kFixtureRoot};
    test::load(g, GetParam().files);
    auto wanted = GetParam().edges;
    std::ranges::sort(wanted);
    EXPECT_EQ(edges_of(g, GetParam().from), wanted);
}

const std::string kBase =
    "package p1;\npublic class Base {\n"
    "  public static int make() { return 1; }\n  public int go() { return 2; }\n"
    "  public static class Inner { public int deep() { return 3; } }\n}\n";

/// The use `code` in a class `V` of `p2`, beside `p1.Base` and a `Base` of another package.
Paths java(std::string what, const std::string& code, std::vector<std::string> edges) {
    return {std::move(what),
            {{"p1/Base.java", kBase},
             {"p3/Base.java",
              "package p3;\npublic class Base { public static int make() { return 9; }\n"
              "  public int go() { return 9; } }\n"},
             {"p2/V.java", "package p2;\n" + code}},
            "p2/V.java",
            std::move(edges)};
}

INSTANTIATE_TEST_SUITE_P(
    Java, PackagePaths,
    ::testing::Values(
        java("a base, and what it hands down",
             "class V extends p1.Base { int in() { return go(); } }\n",
             {"p2/V.java:V -extends[resolved]-> p1/Base.java:Base",
              "p2/V.java:V.in -calls[resolved]-> p1/Base.java:Base.go"}),
        java("a field, a parameter, a result",
             "class V { p1.Base f; p1.Base a(p1.Base x) { return x; } }\n",
             {"p2/V.java:V.f -references[resolved]-> p1/Base.java:Base",
              "p2/V.java:V.a -references[resolved]-> p1/Base.java:Base"}),
        java("a member of a value of the type", "class V { int a(p1.Base x) { return x.go(); } }\n",
             {"p2/V.java:V.a -references[resolved]-> p1/Base.java:Base",
              "p2/V.java:V.a -calls[resolved]-> p1/Base.java:Base.go"}),
        java("new", "class V { Object b() { return new p1.Base(); } }\n",
             {"p2/V.java:V.b -instantiates[resolved]-> p1/Base.java:Base"}),
        java("a static method", "class V { int c() { return p1.Base.make(); } }\n",
             {"p2/V.java:V.c -references[resolved]-> p1/Base.java:Base",
              "p2/V.java:V.c -calls[resolved]-> p1/Base.java:Base.make"}),
        java("instanceof, a cast, a class literal",
             "class V { boolean d(Object o) { return o instanceof p1.Base; }\n"
             "  Object i(Object o) { return (p1.Base) o; }\n  Object h() { return p1.Base.class; } "
             "}\n",
             {"p2/V.java:V.d -references[resolved]-> p1/Base.java:Base",
              "p2/V.java:V.i -references[resolved]-> p1/Base.java:Base",
              "p2/V.java:V.h -references[resolved]-> p1/Base.java:Base"}),
        java("a generic argument", "class V { java.util.List<p1.Base> e; }\n",
             {"p2/V.java:V.e -references[resolved]-> p1/Base.java:Base"}),
        java("a constructor reference", "class V { Object j() { return p1.Base::new; } }\n",
             {"p2/V.java:V.j -instantiates[resolved]-> p1/Base.java:Base"}),
        java("a nested type", "class V { p1.Base.Inner k = new p1.Base.Inner(); }\n",
             {"p2/V.java:V.k -references[resolved]-> p1/Base.java:Base",
              "p2/V.java:V.k -references[resolved]-> p1/Base.java:Base.Inner",
              "p2/V.java:V.k -instantiates[resolved]-> p1/Base.java:Base.Inner"}),
        Paths{"a nested type of its base",
              {{"p1/Base.java", kBase},
               {"p1/Low.java", "package p1;\npublic class Low extends Base {}\n"},
               {"p2/V.java", "package p2;\nclass V { p1.Low.Inner k; }\n"}},
              "p2/V.java",
              {"p2/V.java:V.k -references[resolved]-> p1/Low.java:Low",
               "p2/V.java:V.k -references[resolved]-> p1/Base.java:Base.Inner"}},
        Paths{"a base that is nested, of a class in view",
              {{"p1/Keys.java", "package p1;\npublic class Keys { public int all() { return 1; }\n"
                                "  public static class Key { public int one() { return 1; } } }\n"},
               {"p2/V.java", "package p2;\nimport p1.Keys;\nclass V extends Keys.Key {\n"
                             "  int a() { return one(); }\n  int b() { return all(); }\n}\n"}},
              "p2/V.java",
              {"p2/V.java:V -extends[resolved]-> p1/Keys.java:Keys.Key",
               "p2/V.java:V -references[resolved]-> p1/Keys.java:Keys",
               "p2/V.java:V.a -calls[resolved]-> p1/Keys.java:Keys.Key.one"}},
        // In the head of `Low`, `Prim` is the one beside it: what `Kit.Low` hands down is not seen.
        Paths{"a base called as what another base hands down",
              {{"u/Kit.java", "package u;\npublic interface Kit { interface Prim extends Kit {}\n"
                              "  interface Low extends Prim {} }\n"},
               {"u/V.java", "package u;\nclass V {\n  static class Prim { Prim(int a) { } }\n"
                            "  static class Low extends Prim implements Kit.Low {\n"
                            "    Low(int a) { super(a); }\n  }\n}\n"}},
              "u/V.java",
              {"u/V.java:V.Low -extends[resolved]-> u/V.java:V.Prim",
               "u/V.java:V.Low -extends[resolved]-> u/Kit.java:Kit.Low",
               "u/V.java:V.Low -references[resolved]-> u/Kit.java:Kit",
               "u/V.java:V.Low.Low -calls[resolved]-> u/V.java:V.Prim.Prim"}},
        Paths{"catch, and annotations",
              {{"p1/Oops.java", "package p1;\npublic class Oops extends RuntimeException {}\n"},
               {"p1/Mark.java", "package p1;\npublic @interface Mark {}\n"},
               {"p2/V.java", "package p2;\n@p1.Mark class V {\n"
                             "  @p1.Mark() void g() { try { } catch (p1.Oops x) { } }\n}\n"}},
              "p2/V.java",
              {"p2/V.java:V -decorates[resolved]-> p1/Mark.java:Mark",
               "p2/V.java:V.g -decorates[resolved]-> p1/Mark.java:Mark",
               "p2/V.java:V.g -references[resolved]-> p1/Oops.java:Oops"}},
        Paths{"an interface, and what overrides through it",
              {{"p1/Shape.java", "package p1;\npublic interface Shape { int area(); }\n"},
               {"p2/V.java",
                "package p2;\nclass V implements p1.Shape { public int area() { return 1; } }\n"}},
              "p2/V.java",
              {"p2/V.java:V -extends[resolved]-> p1/Shape.java:Shape",
               "p2/V.java:V.area -overrides[resolved]-> p1/Shape.java:Shape.area"}},
        Paths{
            "a package of more than one name",
            {{"com/acme/Base.java",
              "package com.acme;\npublic class Base { public static int make() { return 1; } }\n"},
             {"com/V.java",
              "package com;\nclass V { int c() { return com.acme.Base.make(); } }\n"}},
            "com/V.java",
            {"com/V.java:V.c -references[resolved]-> com/acme/Base.java:Base",
             "com/V.java:V.c -calls[resolved]-> com/acme/Base.java:Base.make"}},
        // The platform's, whatever the workspace calls the same.
        Paths{"a package that is not here",
              {{"p3/List.java",
                "package p3;\npublic class List { public static List of() { return null; }\n"
                "  public static class Entry {} }\n"},
               {"p2/V.java",
                "package p2;\nclass V {\n  Object a() { return java.util.List.of(); }\n"
                "  java.util.List<String> b;\n  Object f() { return new java.util.List(); }\n"
                "  java.util.Entry g;\n}\n"}},
              "p2/V.java",
              {}},
        // JLS 6.4.2: a variable is before a type, a type before a package.
        Paths{"a variable called as the package",
              {{"p1/Base.java", kBase},
               {"p2/V.java",
                "package p2;\nclass Box { Kit Base; }\nclass Kit { int make() { return 1; } }\n"
                "class V { Box p1; int c() { return p1.Base.make(); } }\n"}},
              "p2/V.java",
              {"p2/V.java:Box.Base -references[resolved]-> p2/V.java:Kit",
               "p2/V.java:V.c -calls[resolved]-> p2/V.java:Kit.make",
               "p2/V.java:V.c -reads[resolved]-> p2/V.java:Box.Base",
               "p2/V.java:V.c -reads[resolved]-> p2/V.java:V.p1",
               "p2/V.java:V.p1 -references[resolved]-> p2/V.java:Box"}},
        Paths{"what is in scope called as the package",
              {{"p1/Base.java", kBase},
               {"p2/V.java",
                "package p2;\nclass V {\n  int c(ext.Box p1) { return p1.Base.make(); }\n"
                "  int d() { var p1 = box(); return p1.Base.make(); }\n"
                "  int f() { for (var p1 : all()) { p1.Base.make(); } return 1; }\n"
                "  Object g() { return all().map(p1 -> p1.Base.make()); }\n"
                "  int h() { try (var p1 = open()) { return p1.Base.make(); } }\n}\n"}},
              "p2/V.java",
              {"p2/V.java:V.c -calls_candidate[heuristic of 1]-> p1/Base.java:Base.make",
               "p2/V.java:V.d -calls_candidate[heuristic of 1]-> p1/Base.java:Base.make",
               "p2/V.java:V.f -calls_candidate[heuristic of 1]-> p1/Base.java:Base.make",
               "p2/V.java:V.g -calls_candidate[heuristic of 1]-> p1/Base.java:Base.make",
               "p2/V.java:V.h -calls_candidate[heuristic of 1]-> p1/Base.java:Base.make"}},
        // The same package in two modules' main sources: this one's, and never a certain other.
        Paths{"a package in two source sets",
              {{"a/src/main/java/p1/Base.java", kBase},
               {"b/src/main/java/p1/Base.java", kBase},
               {"a/src/main/java/p2/V.java", "package p2;\nclass V { p1.Base f; }\n"}},
              "a/src/main/java/p2/V.java",
              {"a/src/main/java/p2/V.java:V.f -references[resolved]-> "
               "a/src/main/java/p1/Base.java:Base"}},
        Paths{"a type called as the package",
              {{"p1/Base.java", kBase},
               {"p2/V.java",
                "package p2;\nclass p1 { static class Base {} }\nclass V { p1.Base f; }\n"}},
              "p2/V.java",
              {"p2/V.java:V.f -references[resolved]-> p2/V.java:p1",
               "p2/V.java:V.f -references[resolved]-> p2/V.java:p1.Base"}}));

const std::string kKotlin =
    "package p1\nopen class Base {\n  fun go(): Int { return 1 }\n  class Inner\n"
    "  companion object { fun of(): Int { return 1 } }\n}\n"
    "interface Shape { fun area(): Int }\nannotation class Mark\n"
    "object One { val n = 1 }\nfun make(): Int { return 1 }\nval top = 1\n";

Paths kotlin(std::string what, const std::string& code, std::vector<std::string> edges) {
    return {std::move(what),
            {{"p1/Base.kt", kKotlin},
             {"p3/Base.kt", "package p3\nclass Base\nfun make(): Int { return 9 }\nval top = 9\n"},
             {"p2/V.kt", "package p2\n" + code}},
            "p2/V.kt",
            std::move(edges)};
}

INSTANTIATE_TEST_SUITE_P(
    Kotlin, PackagePaths,
    ::testing::Values(
        kotlin("a base, and what it hands down",
               "class V : p1.Base() { fun inn(): Int { return go() } }\n",
               {"p2/V.kt:V -extends[resolved]-> p1/Base.kt:Base",
                "p2/V.kt:V.inn -calls[resolved]-> p1/Base.kt:Base.go"}),
        kotlin("an interface", "class V : p1.Shape { override fun area(): Int { return 1 } }\n",
               {"p2/V.kt:V -extends[resolved]-> p1/Base.kt:Shape",
                "p2/V.kt:V.area -overrides[resolved]-> p1/Base.kt:Shape.area"}),
        kotlin("an annotation", "@p1.Mark class V\n",
               {"p2/V.kt:V -decorates[resolved]-> p1/Base.kt:Mark"}),
        kotlin("a type, and a call that makes one", "class V { val f: p1.Base? = p1.Base() }\n",
               {"p2/V.kt:V.f -references[resolved]-> p1/Base.kt:Base",
                "p2/V.kt:V.f -calls[resolved]-> p1/Base.kt:Base"}),
        kotlin("is, as, ::class, a generic argument",
               "class V {\n  fun b(o: Any): Boolean { return o is p1.Base }\n"
               "  fun h(o: Any): Any { return o as p1.Base }\n  fun g(): Any { return "
               "p1.Base::class }\n"
               "  fun c(): List<p1.Base>? { return null }\n}\n",
               {"p2/V.kt:V.b -references[resolved]-> p1/Base.kt:Base",
                "p2/V.kt:V.h -references[resolved]-> p1/Base.kt:Base",
                "p2/V.kt:V.g -references[resolved]-> p1/Base.kt:Base",
                "p2/V.kt:V.c -references[resolved]-> p1/Base.kt:Base"}),
        kotlin(
            "a function and a value of the package",
            "class V {\n  fun i(): Int { return p1.make() }\n  fun j(): Int { return p1.top }\n}\n",
            {"p2/V.kt:V.i -calls[resolved]-> p1/Base.kt:make",
             "p2/V.kt:V.j -reads[resolved]-> p1/Base.kt:top"}),
        kotlin("an object's, a companion's",
               "class V { fun j(): Int { return p1.One.n + p1.Base.of() } }\n",
               {"p2/V.kt:V.j -references[resolved]-> p1/Base.kt:One",
                "p2/V.kt:V.j -reads[resolved]-> p1/Base.kt:One.n",
                "p2/V.kt:V.j -references[resolved]-> p1/Base.kt:Base",
                "p2/V.kt:V.j -calls[resolved]-> p1/Base.kt:Base.of"}),
        kotlin("a member of a value of the type",
               "class V { fun a(x: p1.Base): Int { return x.go() } }\n",
               {"p2/V.kt:V.a -references[resolved]-> p1/Base.kt:Base",
                "p2/V.kt:V.a -calls[resolved]-> p1/Base.kt:Base.go"}),
        kotlin("a nested type", "class V { val k: p1.Base.Inner? = null }\n",
               {"p2/V.kt:V.k -references[resolved]-> p1/Base.kt:Base",
                "p2/V.kt:V.k -references[resolved]-> p1/Base.kt:Base.Inner"}),
        // Built on the nested class, and not on the one around it.
        Paths{
            "a base that is nested",
            {{"p1/Keys.kt", "package p1\nopen class Keys {\n  fun all(): Int { return 1 }\n"
                            "  open class Key { fun one(): Int { return 1 } }\n}\n"},
             {"p2/V.kt", "package p2\nimport p1.Keys\nclass V : Keys.Key() {\n"
                         "  fun a(): Int { return one() }\n  fun b(): Int { return all() }\n}\n"}},
            "p2/V.kt",
            {"p2/V.kt:V -extends[resolved]-> p1/Keys.kt:Keys.Key",
             "p2/V.kt:V -references[resolved]-> p1/Keys.kt:Keys",
             "p2/V.kt:V.a -calls[resolved]-> p1/Keys.kt:Keys.Key.one"}},
        kotlin("a package that is not here",
               "class V { val a = ext.Base(); val b: ext.Base? = null }\n", {}),
        kotlin("what is in scope called as the package",
               "class V {\n  fun d(): Int { val p1 = box(); return p1.Base.of() }\n"
               "  fun g(): Any { return all().map { p1 -> p1.make() } }\n"
               "  fun i(): Any { val (p1, q) = pair(); return p1.make() }\n}\n",
               {"p2/V.kt:V.d -calls_candidate[heuristic of 1]-> p1/Base.kt:Base.of",
                "p2/V.kt:V.g -calls_candidate[heuristic of 2]-> p1/Base.kt:make",
                "p2/V.kt:V.g -calls_candidate[heuristic of 2]-> p3/Base.kt:make",
                "p2/V.kt:V.i -calls_candidate[heuristic of 2]-> p1/Base.kt:make",
                "p2/V.kt:V.i -calls_candidate[heuristic of 2]-> p3/Base.kt:make"}),
        Paths{"a class of Java beside it",
              {{"p1/Base.java", kBase}, {"p1/V.kt", "package p1\nclass V : Base()\n"}},
              "p1/V.kt",
              {"p1/V.kt:V -extends[resolved]-> p1/Base.java:Base"}},
        Paths{"a class of Java",
              {{"p1/Base.java", kBase},
               {"p2/V.kt", "package p2\nclass V : p1.Base() { fun c() = p1.Base.make() }\n"}},
              "p2/V.kt",
              {"p2/V.kt:V -extends[resolved]-> p1/Base.java:Base",
               "p2/V.kt:V.c -references[resolved]-> p1/Base.java:Base",
               "p2/V.kt:V.c -calls[resolved]-> p1/Base.java:Base.make"}}));

/// `Kit.go()` in `p2/V`, and the one `Kit` of the repository in `p1`: which class it means the
/// imports say, and not that no other is called so.
Paths kit(std::string what, const std::string& ext, const std::string& code, bool certain) {
    return {std::move(what),
            {{"p1/Kit." + ext,
              ext == "java" ? "package p1;\npublic class Kit { public static void go() { } }\n"
                            : "package p1\nobject Kit { fun go() {} }\n"},
             {"p2/V." + ext, code}},
            "p2/V." + ext,
            certain ? std::vector<std::string>{"p2/V." + ext + ":V.f -calls[resolved]-> p1/Kit." +
                                                   ext + ":Kit.go",
                                               "p2/V." + ext + ":V.f -references[resolved]-> " +
                                                   "p1/Kit." + ext + ":Kit"}
                    : std::vector<std::string>{"p2/V." + ext +
                                               ":V.f -calls_candidate[heuristic of 1]-> p1/Kit." +
                                               ext + ":Kit.go"}};
}

INSTANTIATE_TEST_SUITE_P(
    ByImport, PackagePaths,
    ::testing::Values(
        kit("Java, no import", "java", "package p2;\nclass V { void f() { Kit.go(); } }\n", false),
        kit("Java, by name", "java",
            "package p2;\nimport p1.Kit;\nclass V { void f() { Kit.go(); } }\n", true),
        kit("Java, on demand", "java",
            "package p2;\nimport p1.*;\nclass V { void f() { Kit.go(); } }\n", true),
        kit("Kotlin, no import", "kt", "package p2\nclass V { fun f() { Kit.go() } }\n", false),
        kit("Kotlin, by name", "kt",
            "package p2\nimport p1.Kit\nclass V { fun f() { Kit.go() } }\n", true),
        kit("Kotlin, on demand", "kt",
            "package p2\nimport p1.*\nclass V { fun f() { Kit.go() } }\n", true)));

/// `Cert` of the packages `a` and `a.b`, used in `a.b` behind `import a.*`: the package's own is
/// meant (JLS 6.4.1), which no import on demand hides, and the import's where it has none.
Paths on_demand(std::string what, const std::string& ext, const std::string& own,
                const std::string& code, std::vector<std::string> edges) {
    return {
        std::move(what),
        {{"a/Cert." + ext, ext == "java" ? "package a;\npublic class Cert { }\n"
                                         : "package a\nopen class Cert\nfun make(s: String) {}\n"
                                           "fun far() {}\n"},
         {"a/b/Own." + ext, own},
         {"a/b/X." + ext, code}},
        "a/b/X." + ext,
        std::move(edges)};
}

INSTANTIATE_TEST_SUITE_P(
    OnDemand, PackagePaths,
    ::testing::Values(
        on_demand("Java, the package's own", "java", "package a.b;\nclass Cert { }\n",
                  "package a.b;\nimport a.*;\nclass X extends Cert { Cert f; }\n",
                  {"a/b/X.java:X -extends[resolved]-> a/b/Own.java:Cert",
                   "a/b/X.java:X.f -references[resolved]-> a/b/Own.java:Cert"}),
        on_demand("Java, none of its own", "java", "package a.b;\nclass Other { }\n",
                  "package a.b;\nimport a.*;\nclass X extends Cert { }\n",
                  {"a/b/X.java:X -extends[resolved]-> a/Cert.java:Cert"}),
        on_demand("Java, imported by its name", "java", "package a.b;\nclass Cert { }\n",
                  "package a.b;\nimport a.Cert;\nclass X extends Cert { }\n",
                  {"a/b/X.java:X -extends[resolved]-> a/Cert.java:Cert"}),
        on_demand("Kotlin, the package's own", "kt",
                  "package a.b\nopen class Cert\nfun make(n: Int) {}\n",
                  "package a.b\nimport a.*\nclass X : Cert() { fun c() { far() } }\n",
                  {"a/b/X.kt:X -extends[resolved]-> a/b/Own.kt:Cert",
                   "a/b/X.kt:X.c -calls[resolved]-> a/Cert.kt:far"}),
        // The import's takes the call where the package's cannot.
        on_demand("Kotlin, a function of both", "kt",
                  "package a.b\nopen class Cert\nfun make(n: Int) {}\n",
                  "package a.b\nimport a.*\nclass X { fun c() { make(\"s\") } }\n",
                  {"a/b/X.kt:X.c -calls_candidate[heuristic of 2]-> a/Cert.kt:make",
                   "a/b/X.kt:X.c -calls_candidate[heuristic of 2]-> a/b/Own.kt:make"})));

// What a file adds, moves or takes away is seen by those that name it in full.
TEST(PackagePathUpdates, FollowThePackage) {
    const std::string v = "package p2;\nclass V extends com.acme.Base { com.acme.Base f; }\n";
    const std::vector<std::string> both{"p2/V.java:V -extends[resolved]-> com/Base.java:Base",
                                        "p2/V.java:V.f -references[resolved]-> com/Base.java:Base"};
    graph::CodeGraph g{parse::LanguageRegistry::builtin(), test::kFixtureRoot};
    test::load(g, {{"p2/V.java", v}});
    EXPECT_EQ(edges_of(g, "p2/V.java"), std::vector<std::string>{});
    test::load(g, {{"com/Base.java", "package com.acme;\npublic class Base {}\n"}});
    EXPECT_EQ(edges_of(g, "p2/V.java"), both);
    test::load(g, {{"com/Base.java", "package com.other;\npublic class Base {}\n"}});
    EXPECT_EQ(edges_of(g, "p2/V.java"), std::vector<std::string>{});
    test::load(g, {{"com/Base.java", "package com.acme;\npublic class Base {}\n"}});
    EXPECT_EQ(edges_of(g, "p2/V.java"), both);
    // A type of that name in view hides the package, for as long as it is there.
    test::load(g, {{"p2/Com.java", "package p2;\nclass com {}\n"}});
    EXPECT_EQ(edges_of(g, "p2/V.java").size(), 2U);
    EXPECT_NE(edges_of(g, "p2/V.java"), both) << "`com` is the class, and has no `acme`";
    test::load(g, {{"p2/Com.java", "package p2;\nclass other {}\n"}});
    EXPECT_EQ(edges_of(g, "p2/V.java"), both);
}

// `W` names neither `Low` nor its package: they stand in the head of `V`, in another file, and
// `Inner` in a third, so what `Low` does is all that tells.
TEST(PackagePathUpdates, ReachThroughAnotherFilesBase) {
    const std::string low = "public class Low extends p1.Base { }\n";
    const std::vector<std::string> inherited{
        "p2/W.java:W -extends[resolved]-> p2/V.java:V",
        "p2/W.java:W.c -calls[resolved]-> p1/Base.java:Base.Inner.deep"};
    graph::CodeGraph g{parse::LanguageRegistry::builtin(), test::kFixtureRoot};
    test::load(g,
               {{"p1/Base.java", kBase},
                {"com/Low.java", "package com.acme;\n" + low},
                {"p2/V.java", "package p2;\nclass V extends com.acme.Low.Inner { }\n"},
                {"p2/W.java", "package p2;\nclass W extends V { int c() { return deep(); } }\n"}});
    EXPECT_EQ(edges_of(g, "p2/W.java"), inherited);
    test::load(g, {{"com/Low.java", "package com.other;\n" + low}});
    EXPECT_NE(edges_of(g, "p2/W.java"), inherited);
    test::load(g, {{"com/Low.java", "package com.acme;\n" + low}});
    EXPECT_EQ(edges_of(g, "p2/W.java"), inherited);
}

} // namespace
