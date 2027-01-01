// C++ names whose meaning the files leave open, or that a nearer declaration
// decides: each of these once had a certain edge to the wrong definition, or
// none to the right one.
#include "cpp_targets.hpp"
#include "edge_cases.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;
using test::Files;
using test::targets;
using test::Targets;
using test::targets_in;

TEST(CppDoubt, ARangeForVariableHidesAFunction) {
    EXPECT_EQ(targets_in("void f();\nvoid run(V v) { for (auto f : v) f(); }\n"), Targets{});
    EXPECT_EQ(targets_in("void f();\nvoid run(V v) { for (auto& [f, g] : v) { f(); } }\n"),
              Targets{});
    // Not yet in what it ranges over, and no longer after the loop.
    EXPECT_EQ(targets_in("V f();\nvoid run() { for (auto f : f()) {} }\n"), Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in("V f();\nvoid run(V v) { for (auto f : v) {} f(); }\n"),
              Targets{"main.cpp:1"});
}

TEST(CppDoubt, ACommentInAScopedEnumImportsNothing) {
    const std::string use = "\nred };\nint run() { return red; }\n";
    EXPECT_EQ(targets_in("enum /* note */ class E {" + use), Targets{});
    EXPECT_EQ(targets_in("enum /* note */ E {" + use), Targets{"main.cpp:2"});
}

TEST(CppDoubt, ATemplateArgumentsNamespaceIsAssociated) {
    const std::string app = "namespace app {\nstruct X {};\nvoid f(const std::vector<X>&);\n}\n";
    // The global one is not the only `f` in question.
    EXPECT_EQ(targets_in(app + "void f(...);\nvoid run(std::vector<app::X> x) { f(x); }\n"),
              (Targets{"? main.cpp:3", "? main.cpp:5", "main.cpp:2"}));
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
    // The enum itself is named by the statement; `v` is the variable.
    EXPECT_EQ(targets_in(code + "int run() { using enum E; return v; }\n}\n", "main.cpp:in::run"),
              (Targets{"main.cpp:3", "main.cpp:5"}));
    EXPECT_EQ(targets_in(code + "int run() { using enum E; return w; }\n}\n", "main.cpp:in::run"),
              (Targets{"main.cpp:5", "main.cpp:6"}));
    EXPECT_EQ(
        targets_in("enum class E {\nv };\nnamespace in { int run() { using enum E; return v; } }\n",
                   "main.cpp:in::run"),
        (Targets{"main.cpp:1", "main.cpp:2"}));
    // An unscoped enum shows its own enumerators, not a namesake's.
    EXPECT_EQ(targets_in("enum class E {\nv };\nnamespace in { enum E {\nw };\n"
                         "int run() { return v; } }\n",
                         "main.cpp:in::run"),
              Targets{});
}

TEST(CppDoubt, AConditionalUsingEnumLeavesTheOuterName) {
    EXPECT_EQ(targets_in("enum class E {\nx };\nenum {\nx };\nint run() {\n#if A\nusing enum E;\n"
                         "#endif\nreturn x;\n}\n"),
              (Targets{"? main.cpp:2", "? main.cpp:4", "main.cpp:1"}));
    EXPECT_EQ(targets_in("enum class E {\nx };\nenum {\nx };\n#if A\nint run() {\nusing enum E;\n"
                         "return x;\n}\n#endif\n"),
              (Targets{"main.cpp:1", "main.cpp:2"}));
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
              (Targets{"? lib.hpp:1", "? lib.hpp:2"}));
}

TEST(CppDoubt, ASystemHeaderIsNotTheWorkspacesCopy) {
    const std::string include = "#include <sys/types.h>\nvoid run() { f(); }\n";
    EXPECT_EQ(targets({{"vendor/compat/sys/types.h", "void f();\n"}, {"main.cpp", include}}),
              Targets{"? vendor/compat/sys/types.h:1"});
    // One an include directory or the file's own holds is what is read.
    EXPECT_EQ(targets({{"include/sys/types.h", "void f();\n"}, {"main.cpp", include}}),
              Targets{"include/sys/types.h:1"});
    // The system has no `net/lobby.hpp`: a directory of that name is the workspace's.
    EXPECT_EQ(targets({{"src/net/lobby.hpp", "void f();\n"},
                       {"main.cpp", "#include \"net/lobby.hpp\"\nvoid run() { f(); }\n"}}),
              Targets{"src/net/lobby.hpp:1"});
    EXPECT_EQ(targets({{"src/net/if.h", "void f();\n"},
                       {"main.cpp", "#include <net/if.h>\nvoid run() { f(); }\n"}}),
              Targets{"? src/net/if.h:1"});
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
    EXPECT_EQ(targets(files), Targets{"examples/archive/api/widget.hpp:1"});
    files["compile_commands.json"] =
        R"([{"directory": "/ws", "file": "main.cpp", "command": "c++ -Iout main.cpp"}])";
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, files);
    EXPECT_EQ(targets(g), Targets{"? examples/archive/api/widget.hpp:1"});
}

// What a compiler reads for "internal.h" is in no directory of the command that is here.
TEST(CppDoubt, ATypeOfAHeaderThatACompileCommandLeadsElsewhereIsAGuess) {
    EdgeCase c{"",
               {{"lib/internal.h", "struct tnfa {\n  int literal;\n};\n"},
                {"main.c", "#include \"internal.h\"\n"
                           "int run(struct tnfa *t) { return t->literal; }\n"}},
               "main.c:run",
               "lib/internal.h:tnfa",
               ""};
    EXPECT_EQ(test::edge(c), "certain") << "nobody says where";
    c.files["compile_commands.json"] =
        R"([{"directory": "/ws", "file": "main.c", "command": "cc -Iout main.c"}])";
    EXPECT_EQ(test::edge(c), "candidate");
    c.to = "lib/internal.h:tnfa.literal";
    EXPECT_NE(test::edge(c), "certain");
    c.files["compile_commands.json"] =
        R"([{"directory": "/ws", "file": "main.c", "command": "cc -Ilib main.c"}])";
    EXPECT_EQ(test::edge(c), "certain");
}

// `normalize(v)`: where nothing says what `v` is, its type may be of any namespace read.
TEST(CppDoubt, AnArgumentOfAnUnknownTypeMayBringItsNamespace) {
    const auto call = [](const std::string& body, const std::string& from = "run") {
        return targets(
            {{"v.h", "namespace geo {\nstruct Vec { float x; };\nVec turn(Vec v);\n"
                     "Vec both(Vec v, Vec w);\n}\nnamespace app {\nint turn(int, int);\n}\n"},
             {"main.cpp", "#include \"v.h\"\n" + body}},
            "main.cpp:" + from);
    };
    EXPECT_EQ(call("void run() { auto v = make(); turn(v); }\n"), Targets{"? v.h:3"});
    EXPECT_EQ(call("template <class T> void run(T v) { turn(v); }\n"), Targets{"? v.h:3"});
    EXPECT_EQ(call("struct H {\n  geo::Vec v;\n  void go() { turn(v); }\n};\n", "H::go"),
              (Targets{"? v.h:3", "main.cpp:3"}));
    // No argument has a namespace: nothing shows one there.
    EXPECT_EQ(call("void run() { turn(1); }\n"), Targets{});
    // Nor does the one in view rule the other out: nothing says that `v` is no `geo::Vec`.
    EXPECT_EQ(call("void turn(int);\nvoid run() { auto v = make(); turn(v); }\n"),
              (Targets{"? main.cpp:2", "? v.h:3"}));
}

} // namespace
