// Overloads: a C++ call is certain only when its argument count, with defaults
// and variadics, leaves exactly one function.
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// The call edges out of main.cpp's `run`, "target provenance" each.
std::vector<std::string> calls(const Files& files, const std::string& from = "main.cpp:run") {
    graph::CodeGraph g;
    test::load(g, files);
    std::vector<std::string> out;
    for (const auto& e : g.dump_edges()) {
        if (e.starts_with(from + " -calls")) {
            out.push_back(e.substr(from.size() + 1));
        }
    }
    return out;
}

std::vector<std::string> calls(const std::string& main) {
    return calls(Files{{"main.cpp", main}});
}

using Edges = std::vector<std::string>;

Edges certain(const std::string& target) {
    return {"-calls[resolved]-> " + target};
}

Edges guesses(const std::vector<std::string>& targets) {
    Edges out;
    for (const auto& t : targets) {
        out.push_back("-calls_candidate[heuristic of " + std::to_string(targets.size()) + "]-> " +
                      t);
    }
    return out;
}

TEST(CppOverloads, AnInlineNamespacesOverloadIsInTheSet) {
    const std::string header =
        "#pragma once\nnamespace lib { inline namespace v1 { void f(); } }\n";
    const std::string mine = "#include \"lib.hpp\"\nnamespace lib { void f(int); }\n";
    const auto at = [&](const std::string& rest, const std::string& from = "main.cpp:run") {
        return calls({{"lib.hpp", header}, {"main.cpp", mine + rest}}, from);
    };
    EXPECT_EQ(at("void run() { lib::f(); }\n"), certain("lib.hpp:lib::v1::f"));
    EXPECT_EQ(at("void run() { lib::f(1); }\n"), certain("main.cpp:lib::f"));
    EXPECT_EQ(at("using namespace lib;\nvoid run() { f(); }\n"), certain("lib.hpp:lib::v1::f"));
    EXPECT_EQ(at("void run() { using namespace lib; f(2); }\n"), certain("main.cpp:lib::f"));
    EXPECT_EQ(at("namespace lib { void run() { f(); } }\n", "main.cpp:lib::run"),
              certain("lib.hpp:lib::v1::f"));
    EXPECT_EQ(at("using lib::f;\nvoid run() { f(); }\n"), certain("lib.hpp:lib::v1::f"));
}

TEST(CppOverloads, NestedInlineNamespacesToo) {
    const Files lib{{"lib.hpp",
                     "#pragma once\nnamespace lib { inline namespace v2 { void f(int, int);\n"
                     "inline namespace fast { void f(); } } }\n"}};
    const auto at = [&](const std::string& rest) {
        auto files = lib;
        files["main.cpp"] = "#include \"lib.hpp\"\nnamespace lib { void f(int); }\n" + rest;
        return calls(files);
    };
    EXPECT_EQ(at("void run() { lib::f(); }\n"), certain("lib.hpp:lib::v2::fast::f"));
    EXPECT_EQ(at("void run() { lib::f(1); }\n"), certain("main.cpp:lib::f"));
    EXPECT_EQ(at("void run() { lib::f(1, 2); }\n"), certain("lib.hpp:lib::v2::f"));
    EXPECT_EQ(at("void run() { lib::v2::f(); }\n"), certain("lib.hpp:lib::v2::fast::f"));
    EXPECT_EQ(at("using namespace lib;\nvoid run() { f(); }\n"),
              certain("lib.hpp:lib::v2::fast::f"));
}

TEST(CppOverloads, TheArgumentCountPicksTheOneThatFits) {
    const std::string two = "void f(int);\nvoid f(int, int);\n";
    EXPECT_EQ(calls(two + "void run() { f(1); }\n"), certain("main.cpp:f"));
    EXPECT_EQ(calls("struct S { void f(); void f(int); void run() { f(1); } };\n"
                    "void run() { S s; }\n")
                  .size(),
              0U);
    EXPECT_EQ(calls({{"main.cpp", "struct S { void f(); void f(int); void run() { f(1); } };\n"}},
                    "main.cpp:S::run"),
              certain("main.cpp:S::f"));
    // Comments are no arguments; `(void)` is no parameter.
    EXPECT_EQ(calls("void g(void);\nvoid h(int);\nvoid run() { g(/* none */); }\n"),
              certain("main.cpp:g"));
}

TEST(CppOverloads, DefaultsAndVariadicsCount) {
    EXPECT_EQ(calls("void f(int, int = 1);\nvoid f();\nvoid run() { f(1); }\n"),
              certain("main.cpp:f"));
    EXPECT_EQ(calls("void f(const char*, ...);\nvoid f();\nvoid run() { f(\"\", 1, 2); }\n"),
              certain("main.cpp:f"));
    EXPECT_EQ(calls("template <class... A> void f(A...);\nvoid f(int);\nvoid run() { f(1, 2); }\n"),
              certain("main.cpp:f"));
    // Both take one argument: which one is the types' business.
    EXPECT_EQ(calls("void f(int, int = 1);\nvoid f(long);\nvoid run() { f(1); }\n"),
              guesses({"main.cpp:f", "main.cpp:f"}));
    // The default is in the header's declaration, the definition is here.
    EXPECT_EQ(calls({{"f.hpp", "#pragma once\nvoid f(int, int = 1);\n"},
                     {"main.cpp", "#include \"f.hpp\"\nvoid f(int a, int b) {}\n"
                                  "void run() { f(1); }\n"}}),
              certain("main.cpp:f"));
}

TEST(CppOverloads, ARepeatedDeclarationIsNoOverload) {
    EXPECT_EQ(calls({{"f.hpp", "#pragma once\nint f();\nclass X { friend int f(); };\nint f();\n"},
                     {"main.cpp", "#include \"f.hpp\"\nint f() { return 1; }\n"
                                  "void run() { f(); }\n"}}),
              certain("main.cpp:f"));
}

TEST(CppOverloads, ACallNoneCanTakeIsNotCertain) {
    EXPECT_EQ(calls("void f(int);\nvoid run() { f(1, 2); }\n"), guesses({"main.cpp:f"}));
    EXPECT_EQ(calls("void f(int);\nvoid run() { f(); }\n"), guesses({"main.cpp:f"}));
}

// A using-declaration read twice brings both; the argument count decides.
TEST(CppOverloads, AUsingDeclarationLeavesTheOneThatFits) {
    const auto with = [](const std::string& body) {
        return calls({{"use.hpp", "using a::f;\n"},
                      {"main.cpp", "namespace a { void f() {} }\n#include \"use.hpp\"\n"
                                   "namespace a { void f(int) {} }\n#include \"use.hpp\"\n"
                                   "void run() { " +
                                       body + " }\n"}});
    };
    EXPECT_EQ(with("f();"), certain("main.cpp:a::f"));
    EXPECT_EQ(with("f(1);"), certain("main.cpp:a::f"));
}

// `= {}` reads as a literal that misses its type; the count is still clear.
TEST(CppOverloads, ABracedDefaultInTheHeaderCounts) {
    const std::string use = "#include \"f.hpp\"\nint f(int a, O o) { return a; }\n"
                            "void run() { f(1); }\n";
    EXPECT_EQ(calls({{"f.hpp", "struct O {};\nint f(int a, O o = {});\n"}, {"main.cpp", use}},
                    "main.cpp:run"),
              certain("main.cpp:f"));
    EXPECT_EQ(calls({{"f.hpp", "class C { void go(); void set(int a, int b = {}); };\n"},
                     {"main.cpp", "#include \"f.hpp\"\nvoid C::go() { set(1); }\n"
                                  "void C::set(int a, int b) {}\n"}},
                    "main.cpp:C::go"),
              certain("main.cpp:C::set"));
}

TEST(CppOverloads, AnUnknownCountDecidesNothing) {
    EXPECT_EQ(
        calls("void f(int);\nvoid f();\ntemplate <class... A> void run(A... a) { f(a...); }\n"),
        guesses({"main.cpp:f", "main.cpp:f"}));
    EXPECT_EQ(calls("void f(int\n#if X\n, int\n#endif\n);\nvoid run() { f(); }\n"),
              certain("main.cpp:f"));
}

// `FullMatch(const string&, re)` calls the `const char*` one its header
// declares and another file defines: the same count, so no certain answer.
TEST(CppOverloads, AHeadersOtherOverloadIsNotThisFilesDefinition) {
    const Files files{
        {"m.hpp", "#pragma once\nbool match(const char*, int);\nbool match(const S&, int);\n"},
        {"main.cpp", "#include \"m.hpp\"\nbool match(const S& s, int n) { return 1; }\n"
                     "void run() { match(\"\", 1); }\n"}};
    for (const auto& e : calls(files)) {
        EXPECT_FALSE(e.starts_with("-calls[")) << e;
    }
    // One declaration there, one definition here: one function.
    EXPECT_EQ(
        calls({{"m.hpp", "#pragma once\nbool match(const S&, int);\n"},
               {"main.cpp", "#include \"m.hpp\"\nbool match(const S& s, int n) { return 1; }\n"
                            "void run() { match(\"\", 1); }\n"}}),
        certain("main.cpp:match"));
}

// A default argument changes no name: only what the function takes.
TEST(CppOverloads, ADefaultAddedInAHeaderReachesItsCallers) {
    graph::CodeGraph g;
    test::load(g, {{"f.hpp", "#pragma once\nvoid f(int, int);\n"},
                   {"main.cpp", "#include \"f.hpp\"\nvoid run() { f(1); }\n"}});
    const std::string certain_edge = "main.cpp:run -calls[resolved]-> f.hpp:f";
    EXPECT_EQ(test::reference_edges(g).find(certain_edge), std::string::npos);
    test::feed(g, "f.hpp", "#pragma once\nvoid f(int, int = 1);\n");
    g.settle();
    EXPECT_NE(test::reference_edges(g).find(certain_edge), std::string::npos)
        << test::reference_edges(g);
}

} // namespace
