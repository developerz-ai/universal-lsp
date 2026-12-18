// C++ names whose meaning the files leave open, or that a nearer declaration
// decides: each of these once had a certain edge to the wrong definition, or
// none to the right one.
#include "cpp_targets.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::targets;
using test::Targets;
using test::targets_in;

TEST(CppDoubt, ClassTemplateParameterKinds) {
    const auto f = test::extract("cpp", "template<class T, int N, template<class> class C, "
                                        "class... R> struct Box {};\n");
    ASSERT_EQ(f.cpp->template_definition, (std::vector<std::uint32_t>{test::find_def(f, "Box")}));
    EXPECT_EQ(f.str(f.cpp->template_kinds.at(0)), "tvmT");
    const auto nested = test::extract("cpp", "template<template<class...> class C, "
                                             "template<class> class... Cs> struct Nested {};\n");
    EXPECT_EQ(nested.str(nested.cpp->template_kinds.at(0)), "mM");
    const auto defaults = test::extract("cpp", "template<class T = decltype(f(args...)), "
                                               "class U = app::X, int N = f(args...)> "
                                               "struct Defaults {};\n");
    EXPECT_EQ(defaults.str(defaults.cpp->template_kinds.at(0)), "ttv");
}

TEST(CppDoubt, ARangeForVariableHidesAFunction) {
    EXPECT_EQ(targets_in("void f();\nvoid run(V v) { for (auto f : v) f(); }\n"), Targets{});
    EXPECT_EQ(targets_in("void f();\nvoid run(V v) { for (auto& [f, g] : v) { f(); } }\n"),
              Targets{});
    // Not yet in what it ranges over, and no longer after the loop.
    EXPECT_EQ(targets_in("V f();\nvoid run() { for (auto f : f()) {} }\n"), Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in("V f();\nvoid run(V v) { for (auto f : v) {} f(); }\n"),
              Targets{"main.cpp:1"});

    const std::string use = "\nred };\nint run() { return red; }\n";
    EXPECT_EQ(targets_in("enum /* note */ class E {" + use), Targets{});
    EXPECT_EQ(targets_in("enum /* note */ E {" + use), Targets{"main.cpp:2"});

    const std::string app = "namespace app {\nstruct X {};\nvoid f(const std::vector<X>&);\n}\n";
    // The global one is not the only `f` in question.
    EXPECT_EQ(targets_in(app + "void f(...);\nvoid run(std::vector<app::X> x) { f(x); }\n"),
              (Targets{"? main.cpp:3", "? main.cpp:5", "main.cpp:2"}));

    EXPECT_EQ(targets_in("namespace value { constexpr int n = 1;\nvoid f(...);\n}\n"
                         "template<int> struct Box {};\nvoid f(...);\n"
                         "void run(Box<value::n> x) { f(x); }\n"),
              (Targets{"main.cpp:4", "main.cpp:5"}));
    EXPECT_EQ(targets_in("namespace value { struct X { static int n; };\nvoid f(...);\n}\n"
                         "template<int*> struct Box {};\nvoid f(...);\n"
                         "void run(Box<&value::X::n> x) { f(x); }\n"),
              (Targets{"main.cpp:4", "main.cpp:5"}));
    EXPECT_EQ(targets_in("namespace value { struct X {};\nvoid f(...);\n}\n"
                         "template<int> struct Box {};\nvoid f(...);\n"
                         "void run(Box<sizeof(value::X)> x) { f(x); }\n"),
              (Targets{"main.cpp:1", "main.cpp:4", "main.cpp:5"}));

    graph::CodeGraph g;
    test::load(g, {{"main.cpp", "namespace app { struct X {}; }\n"
                                "template<int...> struct Pack {};\nvoid f(...);\n"
                                "void run(Pack<sizeof(app::X)> x) { f(x); }\n"}});
    const auto file = g.resolver().find("main.cpp");
    ASSERT_TRUE(file);
    const auto& facts = g.resolver().surface(*file);
    bool saw_call = false;
    bool saw_type_reference = false;
    for (const auto& edge : g.resolver().edges(*file)) {
        if (edge.from_def == extract::kNone || edge.to.def == extract::kNone ||
            facts.str(facts.defs.qualified_name[edge.from_def]) != "run") {
            continue;
        }
        const auto target =
            g.resolver()
                .surface(edge.to.file)
                .str(g.resolver().surface(edge.to.file).defs.qualified_name[edge.to.def]);
        if (target == "app::X") {
            saw_type_reference = true;
            EXPECT_FALSE(graph::is_call(edge.kind));
        }
        if (target == "f") {
            saw_call = saw_call || graph::is_call(edge.kind);
        }
    }
    EXPECT_TRUE(saw_type_reference);
    EXPECT_TRUE(saw_call);

    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "template<int...> struct Pack {};\nvoid f(...);\n"
                         "void run(Pack<1, sizeof(app::X)> x) { f(x); }\n"),
              (Targets{"main.cpp:1", "main.cpp:4", "main.cpp:5"}));

    // The enclosing specialization's argument is not associated; Inner's is.
    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "namespace other { struct Y {};\nvoid f(...);\n}\n"
                         "template<class> struct Outer { template<class> struct Inner {}; };\n"
                         "void f(...);\nvoid run(Outer<app::X>::Inner<other::Y> x) { f(x); }\n"),
              (Targets{"? main.cpp:5", "? main.cpp:8", "main.cpp:1", "main.cpp:4", "main.cpp:7"}));
    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "namespace other { struct Y {};\nvoid f(...);\n}\n"
                         "template<class> struct Outer { template<class> struct Inner {}; };\n"
                         "void f(...);\nvoid run(Outer<app::X> ::Inner<other::Y> x) { f(x); }\n"),
              (Targets{"? main.cpp:5", "? main.cpp:8", "main.cpp:1", "main.cpp:4", "main.cpp:7"}));

    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "template<class T = app::X> struct Box {};\nvoid f(...);\n"
                         "void run(Box<> x) { f(x); }\n"),
              (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:4"}));
}

TEST(CppDoubt, DefaultTypeUsesDeclarationScopeAndExplicitArgumentsOverrideIt) {
    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n"
                         "template<class T = X> struct Box {}; }\n"
                         "namespace other { struct X {};\nvoid f(...);\n"
                         "void run(app::Box<> x) { f(x); } }\n",
                         "main.cpp:other::run"),
              (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:3"}));
    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n"
                         "template<class T = X> struct Box {}; }\n"
                         "namespace other { struct Y {};\nvoid f(...);\n"
                         "void run(app::Box<Y> x) { f(x); } }\n",
                         "main.cpp:other::run"),
              (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:3", "main.cpp:4"}));

    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "namespace holder { struct H { using type = app::X; }; }\n"
                         "template<class T, class U = typename T::type> struct Box {};\n"
                         "void f(...);\nvoid run(Box<holder::H> x) { f(x); }\n"),
              (Targets{"? main.cpp:2", "? main.cpp:6", "main.cpp:4", "main.cpp:5"}));

    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "namespace holder { struct H { using type = app::X; }; }\n"
                         "template<class First, class Second, class U = typename Second::type> "
                         "struct Box {};\n"
                         "void f(...);\nvoid run(Box<int, holder::H> x) { f(x); }\n"),
              (Targets{"? main.cpp:2", "? main.cpp:6", "main.cpp:4", "main.cpp:5"}));

    const std::string prefix = "namespace app { struct X {};\nvoid f(...);\n}\n";
    EXPECT_EQ(targets({{"forward.hpp", "namespace app { struct X {}; void f(...); }\n"
                                       "template<class T = app::X> struct Box;\n"},
                       {"main.cpp", "#include \"forward.hpp\"\ntemplate<class T> struct Box {};\n"
                                    "void f(...);\nvoid run(Box<> x) { f(x); }\n"}},
                      "main.cpp:run"),
              (Targets{"? forward.hpp:1", "? main.cpp:3", "main.cpp:2"}));
    EXPECT_EQ(targets_in(prefix + "namespace holder { struct H { using type = app::X; }; }\n"
                                  "template<class T, class U = typename T::type> struct Box;\n"
                                  "template<class A, class B> struct Box {};\n"
                                  "void f(...);\nvoid run(Box<holder::H> x) { f(x); }\n"),
              (Targets{"? main.cpp:2", "? main.cpp:7", "main.cpp:4", "main.cpp:6"}));
    const std::string suffix = "\nvoid f(...);\nvoid run(Box<holder::H> x) { f(x); }\n";
    EXPECT_EQ(
        targets_in(prefix +
                   "template<class T = app::X> struct Box;\ntemplate<class T> struct Box {};\n"
                   "void f(...);\nvoid run(Box<> x) { f(x); }\n"),
        (Targets{"? main.cpp:2", "? main.cpp:6", "main.cpp:5"}));
    for (const std::string body :
         {"namespace holder { using A = app::X; struct H { using type = A; }; }\n"
          "template<class T, class U = typename T::type> struct Box {};",
          "namespace holder { struct H { using A = app::X; using type = A; }; }\n"
          "template<class T, class U = typename T::type> struct Box {};",
          "namespace holder { struct H { using type = app::X; }; }\n"
          "template<class> struct Wrap {}; template<class T, class U = Wrap<typename T::type>> "
          "struct Box {};",
          "namespace holder { struct H { using type = app::X; }; }\n"
          "template<class T, class U = T, class V = typename U::type> struct Box {};"}) {
        SCOPED_TRACE(body);
        EXPECT_EQ(targets_in(prefix + body + suffix),
                  (Targets{"? main.cpp:2", "? main.cpp:6", "main.cpp:4", "main.cpp:5"}));
    }
    EXPECT_EQ(targets_in(prefix + "namespace holder { struct H { using type = app::X; }; }\n"
                                  "template<class T = holder::H, class U = typename T::type> "
                                  "struct Box {};\nvoid f(...);\nvoid run(Box<> x) { f(x); }\n"),
              (Targets{"? main.cpp:2", "? main.cpp:6", "main.cpp:5"}));
    EXPECT_EQ(
        targets_in(
            "struct H { using A = B; using B = A; using type = A; };\ntemplate<class T, class U = "
            "typename T::type> struct Box {};\nvoid f(...);\nvoid run(Box<H> x) { f(x); }\n"),
        (Targets{"main.cpp:1", "main.cpp:2", "main.cpp:3"}));

    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "namespace other { struct Y {};\nvoid f(...);\n}\n"
                         "template<class T = app::X> struct Box {};\nvoid f(...);\n"
                         "void run(Box<other::Y> x) { f(x); }\n"),
              (Targets{"? main.cpp:5", "? main.cpp:8", "main.cpp:4", "main.cpp:7"}));

    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "template<int, class> struct Box {};\nvoid f(...);\n"
                         "void run(Box<1 << 2, app::X> x) { f(x); }\n"),
              (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:1", "main.cpp:4"}));
}

TEST(CppDoubt, TypeTemplatePacksAssociateNestedArguments) {
    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "template<class...> struct Pack {};\n"
                         "template<class> struct Box {};\nvoid f(...);\n"
                         "void run(Box<Pack<app::X>> x) { f(x); }\n"),
              (Targets{"? main.cpp:2", "? main.cpp:6", "main.cpp:1", "main.cpp:4", "main.cpp:5"}));
}

TEST(CppDoubt, MissingTemplateDeclarationKeepsTypeCandidatesUncertain) {
    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "void f(...);\nvoid run(Missing<app::X> x) { f(x); }\n"),
              (Targets{"? main.cpp:2", "? main.cpp:4", "main.cpp:1"}));
}

TEST(CppDoubt, AmbiguousTemplateDeclarationsPreserveTypeCandidates) {
    EXPECT_EQ(
        targets_in("namespace a { template<class> struct Box {}; }\n"
                   "namespace b { template<int> struct Box {}; }\n"
                   "namespace app { struct X {};\nvoid f(...);\n}\n"
                   "using namespace a;\nusing namespace b;\n"
                   "void f(...);\nvoid run(Box<app::X> x) { f(x); }\n"),
        (Targets{"? main.cpp:1", "? main.cpp:2", "? main.cpp:4", "? main.cpp:8", "main.cpp:3"}));

    for (const auto* declarations : {"namespace a { struct Box {}; }\n"
                                     "namespace b { template<int> struct Box {}; }\n",
                                     "namespace a { template<int> struct Box {}; }\n"
                                     "namespace b { struct Box {}; }\n"}) {
        EXPECT_EQ(targets_in(std::string(declarations) +
                             "namespace app { struct X {};\nvoid f(...);\n}\n"
                             "using namespace a;\nusing namespace b;\n"
                             "void f(...);\nvoid run(Box<app::X> x) { f(x); }\n"),
                  (Targets{"? main.cpp:1", "? main.cpp:2", "? main.cpp:4", "? main.cpp:8",
                           "main.cpp:3"}));
    }

    for (const auto* declarations : {"namespace a { template<class> struct Box {}; }\n"
                                     "namespace b { template<int> struct Box {}; }\n"
                                     "namespace c { template<int> struct Box {}; }\n",
                                     "namespace a { template<int> struct Box {}; }\n"
                                     "namespace b { template<class> struct Box {}; }\n"
                                     "namespace c { template<int> struct Box {}; }\n"}) {
        EXPECT_EQ(targets_in(std::string(declarations) +
                             "namespace app { struct X {};\nvoid f(...);\n}\n"
                             "using namespace a; using namespace b; using namespace c;\n"
                             "void f(...);\nvoid run(Box<app::X> x) { f(x); }\n"),
                  (Targets{"? main.cpp:1", "? main.cpp:2", "? main.cpp:3", "? main.cpp:5",
                           "? main.cpp:8", "main.cpp:4"}));
    }

    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "void f(...);\nvoid run(Missing<sizeof(app::X)> x) { f(x); }\n"),
              (Targets{"main.cpp:1", "main.cpp:4"}));
    EXPECT_EQ(targets_in("namespace app { struct X {};\nvoid f(...);\n}\n"
                         "void f(...);\nvoid run(Missing<app::X{}> x) { f(x); }\n"),
              (Targets{"main.cpp:1", "main.cpp:4"}));
}

TEST(CppDoubt, RawStringDefaultDoesNotCreateConditionalParameters) {
    for (const auto* value :
         {"= R\"tag(\n#if FOO\n#endif\n)tag\"", "s = R\"tag(\n#if FOO\n#endif\n)tag\"",
          "s = u8R\"(\n#if FOO\n#endif\n)\""}) {
        SCOPED_TRACE(value);
        EXPECT_EQ(targets_in(std::string("void f(int);\nvoid f(int, int, const char* ") + value +
                             ");\nvoid run() { f(1); }\n"),
                  (Targets{"main.cpp:1"}));
    }
}

TEST(CppDoubt, ACommentInANamespaceAliasIsNotItsName) {
    const std::string lib = "namespace lib { namespace in {\nvoid f();\n} }\n";
    for (const auto* alias :
         {"namespace /* note */ fs = lib::in;\n", "namespace fs = /* note */ lib::in;\n",
          "namespace fs = lib::in /* note */;\n"}) {
        EXPECT_EQ(targets_in(lib + alias + "void run() { fs::f(); }\n"), Targets{"main.cpp:2"})
            << alias;
    }
}

TEST(CppDoubt, ALocalOfAnotherBranchLeavesTheRead) {
    const std::string code = "enum E {\nx };\n";
    EXPECT_EQ(targets_in(code + "int run() {\n#if A\nint x = 1;\n#else\nreturn x;\n#endif\n}\n"),
              Targets{"main.cpp:2"});
    // Read after the `#if`: the local, if there is one.
    EXPECT_EQ(targets_in(code + "int run() {\n#if A\nint x = 1;\n#endif\nreturn x;\n}\n"),
              Targets{"? main.cpp:2"});
    // In its own branch, or under a local of the whole body: no enumerator.
    EXPECT_EQ(targets_in(code + "int run() {\n#if A\nint x = 1;\nreturn x;\n#endif\n}\n"),
              Targets{});
    EXPECT_EQ(targets_in(code + "int run(int x) {\n{\n#if A\nint x = 1;\n#else\nreturn x;\n"
                                "#endif\n}\n}\n"),
              Targets{});
}

TEST(CppDoubt, UsingEnumTakesTheNearestEnum) {
    const std::string code = "enum class E {\nv };\nint v;\nnamespace in {\nenum class E {\nw };\n";
    EXPECT_EQ(targets_in(code + "int run() { using enum E; return v; }\n}\n", "main.cpp:in::run"),
              Targets{});
    EXPECT_EQ(targets_in(code + "int run() { using enum E; return w; }\n}\n", "main.cpp:in::run"),
              Targets{"main.cpp:6"});
    EXPECT_EQ(
        targets_in("enum class E {\nv };\nnamespace in { int run() { using enum E; return v; } }\n",
                   "main.cpp:in::run"),
        Targets{"main.cpp:2"});
    // An unscoped enum shows its own enumerators, not a namesake's.
    EXPECT_EQ(targets_in("enum class E {\nv };\nnamespace in { enum E {\nw };\n"
                         "int run() { return v; } }\n",
                         "main.cpp:in::run"),
              Targets{});
}

TEST(CppDoubt, AConditionalUsingEnumLeavesTheOuterName) {
    EXPECT_EQ(targets_in("enum class E {\nx };\nenum {\nx };\nint run() {\n#if A\nusing enum E;\n"
                         "#endif\nreturn x;\n}\n"),
              (Targets{"? main.cpp:2", "? main.cpp:4"}));
    EXPECT_EQ(targets_in("enum class E {\nx };\nenum {\nx };\n#if A\nint run() {\nusing enum E;\n"
                         "return x;\n}\n#endif\n"),
              Targets{"main.cpp:2"});
}

TEST(CppDoubt, AnUnnamedNamespacesDirectiveHoldsAfterIt) {
    const Files lib{{"lib.hpp", "#pragma once\nnamespace lib {\nvoid f();\n}\n"
                                "namespace { using namespace lib; }\n"}};
    auto files = lib;
    files["main.cpp"] = "#include \"lib.hpp\"\nvoid run() { f(); }\n";
    EXPECT_EQ(targets(files), Targets{"lib.hpp:3"});
    EXPECT_EQ(targets_in("namespace lib {\nvoid f();\n}\nnamespace { using namespace lib; }\n"
                         "void run() { f(); }\n"),
              Targets{"main.cpp:2"});
    // Only in the namespace it is written in.
    EXPECT_EQ(targets_in("namespace lib {\nvoid f();\n}\n"
                         "namespace in { namespace { using namespace lib; } }\n"
                         "void g();\nvoid run() { g(); in::f(); }\n"),
              (Targets{"main.cpp:2", "main.cpp:5"}));
}

TEST(CppDoubt, AnAliasOfAnotherBranchLeavesTheOuterOne) {
    EXPECT_EQ(targets_in("namespace a {\nvoid f();\n}\nnamespace b {\nvoid f();\n}\n"
                         "namespace X = a;\nvoid run() {\n#if A\nnamespace X = b;\n#else\n"
                         "X::f();\n#endif\n}\n"),
              Targets{"main.cpp:2"});
}

TEST(CppDoubt, AQualifiedPathFollowsDirectives) {
    const std::string a = "namespace b { namespace c {\nvoid f();\n} }\n"
                          "namespace a { using namespace b; }\n";
    EXPECT_EQ(targets_in(a + "namespace alias = a::c;\nvoid run() { alias::f(); }\n"),
              Targets{"main.cpp:2"});
    EXPECT_EQ(targets_in(a + "void run() { a::c::f(); }\n"), Targets{"main.cpp:2"});
    // Its own member first, and two that nominate each other end.
    EXPECT_EQ(targets_in(a + "namespace a { namespace c {\nvoid f();\n} }\n"
                             "void run() { a::c::f(); }\n"),
              Targets{"main.cpp:6"});
    EXPECT_EQ(targets_in("namespace b {}\nnamespace a { using namespace b; }\n"
                         "namespace b { using namespace a; namespace d {\nvoid f();\n} }\n"
                         "void run() { a::d::f(); }\n"),
              Targets{"main.cpp:4"});
}

TEST(CppDoubt, AConditionalNamespaceLeavesTheOuterOne) {
    const std::string code = "namespace a {\nvoid f();\n}\nnamespace b {\n#if A\n"
                             "namespace a {\nvoid f();\n}\n#endif\n";
    EXPECT_EQ(targets_in(code + "using namespace a;\nvoid run() { f(); }\n}\n", "main.cpp:b::run"),
              (Targets{"? main.cpp:2", "? main.cpp:7"}));
    EXPECT_EQ(targets_in(code + "void run() { a::f(); }\n}\n", "main.cpp:b::run"),
              (Targets{"? main.cpp:2", "? main.cpp:7"}));
    // Past a namespace between them that says nothing.
    EXPECT_EQ(targets_in("namespace a {\nvoid f();\n}\nnamespace b { namespace c {\n#if A\n"
                         "namespace a {\nvoid f();\n}\n#endif\nvoid run() { a::f(); }\n} }\n",
                         "main.cpp:b::c::run"),
              (Targets{"? main.cpp:2", "? main.cpp:7"}));
}

TEST(CppDoubt, WhatAnIfHoldsIsNotCertainOutsideIt) {
    const std::string widget = "#if A\nstruct Widget {};\n#endif\n";
    EXPECT_EQ(targets_in(widget + "void run() { Widget* p; }\n"), Targets{"? main.cpp:2"});
    EXPECT_EQ(targets_in("#if A\nstruct Widget {};\nvoid run() { Widget* p; }\n#endif\n"),
              Targets{"main.cpp:2"});
    EXPECT_EQ(targets_in("#if A\nvoid f();\n#endif\nvoid run() { f(); }\n"),
              Targets{"? main.cpp:2"});
    // Nor is the one overload that fits, when another is always there.
    EXPECT_EQ(targets_in("#if A\nvoid f(int);\n#endif\nvoid f();\nvoid run() { f(1); }\n"),
              Targets{"? main.cpp:2"});
}

TEST(CppDoubt, TheSameConditionIsNoDoubt) {
    const std::string f = "#if A && \\\n  B // either\nvoid f();\n";
    const std::string run = "void run() { f(); }\n#endif\n";
    EXPECT_EQ(targets_in(f + "#endif\n#if A&&B /* or */\n" + run), Targets{"main.cpp:3"});
    EXPECT_EQ(targets_in(f + "#endif\n#if A\n" + run), Targets{"? main.cpp:3"});
    EXPECT_EQ(targets_in(f + "#endif\n#if A\n#if A&&B\n" + run + "#endif\n"),
              Targets{"main.cpp:3"});
    // An `#else` is what the branches before it are not.
    const std::string other = "#if A\n#else\nvoid f();\n#endif\n";
    EXPECT_EQ(targets_in(other + "#if A\n#else\n" + run), Targets{"main.cpp:3"});
    EXPECT_EQ(targets_in(other + "#if B\n#else\n" + run), Targets{"? main.cpp:3"});
    EXPECT_EQ(targets({{"f.hpp", f + "#endif\n"},
                       {"main.cpp", "#include \"f.hpp\"\n#if A && B\n" + run}}),
              Targets{"f.hpp:3"});
}

// `#ifndef X` / `#define X` is read the first time, around a part of a file too.
TEST(CppDoubt, AGuardIsNoDoubt) {
    EXPECT_EQ(targets_in("#ifndef A\n#define A\nvoid f();\n#endif\nvoid run() { f(); }\n"),
              Targets{"main.cpp:3"});
    EXPECT_EQ(targets_in("#ifndef A\n#define B\nvoid f();\n#endif\nvoid run() { f(); }\n"),
              Targets{"? main.cpp:3"});
    EXPECT_EQ(targets_in("#ifndef A\n#define A\nvoid f();\n#else\n#endif\nvoid run() { f(); }\n"),
              Targets{"? main.cpp:3"});
}

// In a body, or of a macro the file has defined, it is a switch.
TEST(CppDoubt, AGuardThatMayBeClosedIsADoubt) {
    const std::string body = "#ifndef X\n#define X\nint n = 1;\n#endif\nreturn n;\n}\n";
    EXPECT_EQ(targets_in("enum {\nn };\nint run() {\n" + body), Targets{"? main.cpp:2"});
    EXPECT_EQ(targets_in("#define X\n#ifndef X\n#define X\nvoid f();\n#endif\n"
                         "void run() { f(); }\n"),
              Targets{"? main.cpp:4"});
    // Nor is the second of two: the first defined it.
    EXPECT_EQ(targets_in("#ifndef X\n#define X\nint n;\n#endif\n#ifndef X\n#define X\nvoid f();\n"
                         "#endif\nvoid run() { f(); }\n"),
              Targets{"? main.cpp:7"});
}

TEST(CppDoubt, AnInlineNamespacesTypeBringsTheNamespaceAroundIt) {
    EXPECT_EQ(targets_in("namespace n { inline namespace v { struct X {}; }\nvoid f(v::X);\n}\n"
                         "void run(n::X x) { f(x); }\n"),
              (Targets{"main.cpp:1", "main.cpp:2"}));
}

TEST(CppDoubt, AnArgumentsNamespaceAddsAnOverloadOfTheSameName) {
    const Files files{{"n.hpp", "#pragma once\nnamespace n {\nstruct X {};\nvoid f(X);\n}\n"},
                      {"main.cpp", "namespace n {\nvoid f(int);\n}\nusing n::f;\n"
                                   "#include \"n.hpp\"\nvoid run(n::X x) { f(x); }\n"}};
    EXPECT_EQ(targets(files), (Targets{"? main.cpp:2", "? n.hpp:4", "n.hpp:3"}));
}

TEST(CppDoubt, ADefinitionElsewhereLeavesNoDoubt) {
    const Files files{{"n.hpp", "#pragma once\nnamespace n {\nvoid f(int);\n}\n"},
                      {"other.cpp", "namespace n {\nvoid f(double) {}\n}\n"},
                      {"main.cpp", "#include \"n.hpp\"\nvoid run() { n::f(1); }\n"}};
    EXPECT_EQ(targets(files), Targets{"n.hpp:3"});
    auto defined = files;
    defined["n.cpp"] = "#include \"n.hpp\"\nvoid n::f(const int a) {}\n"; // one function
    EXPECT_EQ(targets(defined), Targets{"n.hpp:3"});
}

// No include shows the definition: a guess, however it is spelled.
TEST(CppDoubt, AnUnseenQualifiedNameIsAGuess) {
    EXPECT_EQ(targets({{"lib.cpp", "namespace lib {\nvoid f() {}\n}\n"},
                       {"main.cpp", "void run() { lib::f(); }\n"}}),
              Targets{"? lib.cpp:2"});
    EXPECT_EQ(targets({{"lib.hpp", "struct Lib {\nstatic void go();\n};\n"},
                       {"main.cpp", "void run() { Lib::go(); }\n"}}),
              Targets{"? lib.hpp:2"});
}

TEST(CppDoubt, ASystemHeaderIsNotTheWorkspacesCopy) {
    const std::string include = "#include <sys/types.h>\nvoid run() { f(); }\n";
    EXPECT_EQ(targets({{"vendor/compat/sys/types.h", "void f();\n"}, {"main.cpp", include}}),
              Targets{"? vendor/compat/sys/types.h:1"});
    // A conventional directory name alone does not establish a search path.
    EXPECT_EQ(targets({{"include/sys/types.h", "void f();\n"}, {"main.cpp", include}}),
              Targets{"? include/sys/types.h:1"});
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(g,
               {{"include/sys/types.h", "void f();\n"},
                {"main.cpp", include},
                {"compile_commands.json",
                 R"([{"directory":"/ws","file":"main.cpp","command":"c++ -Iinclude main.cpp"}])"}});
    EXPECT_EQ(targets(g), Targets{"include/sys/types.h:1"});
}

TEST(CppDoubt, AMemberOfAnotherBranchHidesNothing) {
    const auto in = [](const std::string& member) {
        return targets_in("struct X {};\nstruct C {\n#if A\n" + member +
                              "\n#else\nvoid run() { X* p; }\n#endif\n};\n",
                          "main.cpp:C::run");
    };
    EXPECT_EQ(in("using X = int;"), Targets{"main.cpp:1"});
    EXPECT_EQ(in("struct X {};"), Targets{"main.cpp:1"});
}

TEST(CppDoubt, AStaticFunctionOfAHeaderIsDefinedThere) {
    EXPECT_EQ(targets({{"n.hpp", "#pragma once\nnamespace n {\nstatic int f() { return 1; }\n}\n"},
                       {"other.cpp", "namespace n {\nint f() { return 2; }\n}\n"},
                       {"main.cpp", "#include \"n.hpp\"\nint run() { return n::f(); }\n"}}),
              Targets{"n.hpp:3"});
}

TEST(CppDoubt, AConfiguredIncludePathIsNotGuessedPast) {
    Files files{{"examples/archive/api/widget.hpp", "void f();\n"},
                {"main.cpp", "#include <api/widget.hpp>\nvoid run() { f(); }\n"}};
    EXPECT_EQ(targets(files), Targets{"? examples/archive/api/widget.hpp:1"});
    files["compile_commands.json"] =
        R"([{"directory": "/ws", "file": "main.cpp", "command": "c++ -Iout main.cpp"}])";
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(g, files);
    EXPECT_EQ(targets(g), Targets{"? examples/archive/api/widget.hpp:1"});
}

} // namespace
