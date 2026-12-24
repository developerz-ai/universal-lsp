// Overloads: a C++ call is certain only when its argument count, with defaults
// and variadics, leaves exactly one function.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::targets;
using test::Targets;
using test::targets_in;

/// The call edges out of main.cpp's `run`, "target provenance" each.
std::vector<std::string> calls(const Files& files, const std::string& from = "main.cpp:run") {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    EXPECT_EQ(targets_in(two + "void run() { f(1); }\n"), Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in(two + "void run() { f(1, 2); }\n"), Targets{"main.cpp:2"});
    const std::string members = "struct S {\nvoid f();\nvoid f(int);\n";
    EXPECT_EQ(targets_in(members + "};\nvoid run() { S s; }\n"), Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in(members + "void run() { f(1); } };\n", "main.cpp:S::run"),
              Targets{"main.cpp:3"});
    // Comments are no arguments; `(void)` is no parameter.
    EXPECT_EQ(targets_in("void g(int);\nvoid g(void);\nvoid run() { g(/* none */); }\n"),
              Targets{"main.cpp:2"});
}

TEST(CppOverloads, DefaultsAndVariadicsCount) {
    EXPECT_EQ(targets_in("void f(int, int = 1);\nvoid f();\nvoid run() { f(1); }\n"),
              Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in("void f(const char*, ...);\nvoid f();\nvoid run() { f(\"\", 1, 2); }\n"),
              Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in("template <class... A> void f(A...);\nvoid f(int);\n"
                         "void run() { f(1, 2); }\n"),
              Targets{"main.cpp:1"});
    // Both take one argument: which one is the types' business.
    EXPECT_EQ(targets_in("void f(int, int = 1);\nvoid f(long);\nvoid run() { f(1); }\n"),
              (Targets{"? main.cpp:1", "? main.cpp:2"}));
    // The default is in the header's declaration, the definition is here.
    EXPECT_EQ(targets({{"f.hpp", "#pragma once\nvoid f(int, int = 1);\n"},
                       {"main.cpp", "#include \"f.hpp\"\nvoid f(int a, int b) {}\n"
                                    "void run() { f(1); }\n"}}),
              Targets{"main.cpp:2"});
}

// `b::f`'s default is not `a::f`'s, nor is one this file never reads.
TEST(CppOverloads, ADefaultComesFromTheSameFunction) {
    const std::string a = "namespace a {\nvoid f(int);\nvoid f(int, int);\n}\n";
    Files files{{"main.cpp", a + "void run() { a::f(1); }\n"},
                {"b.hpp", "namespace b { void f(int, int = 0); }\n"}};
    EXPECT_EQ(targets(files), Targets{"main.cpp:2"});
    files["b.hpp"] = "namespace a { void f(int, int = 0); }\n";
    EXPECT_EQ(targets(files), Targets{"main.cpp:2"});
    files["main.cpp"] = "#include \"b.hpp\"\n" + files["main.cpp"];
    EXPECT_EQ(targets(files), (Targets{"? main.cpp:3", "? main.cpp:4"}));
}

TEST(CppOverloads, ADefaultAddedAfterTheCallIsNone) {
    const std::string both = "void f(int, int);\nvoid f(int);\n";
    const std::string run = "void run() { f(1); }\n";
    const std::string later = "void f(int, int = 0);\n";
    EXPECT_EQ(targets_in(both + run + later), Targets{"main.cpp:2"});
    EXPECT_EQ(targets_in(both + later + run),
              (Targets{"? main.cpp:1", "? main.cpp:2", "? main.cpp:3"}));
    // A member's body is read after its whole class.
    EXPECT_EQ(targets_in("struct S {\nvoid run() { f(1); }\nvoid f(int, int = 0);\n};\n"
                         "void S::f(int a, int b) {}\n",
                         "main.cpp:S::run"),
              Targets{"main.cpp:5"});
}

// As many parameters, of other types: two functions, and the argument's type
// says which is called.
TEST(CppOverloads, AsManyParametersAreNotTheSameFunction) {
    const auto at = [](const std::string& declared, const std::string& defined) {
        return targets({{"f.hpp", "#pragma once\nvoid f(" + declared + ");\n"},
                        {"main.cpp", "#include \"f.hpp\"\nvoid f(" + defined +
                                         ") {}\nvoid run() { f(\"\"); }\n"}});
    };
    EXPECT_EQ(at("const char*", "int n"), (Targets{"? f.hpp:2", "? main.cpp:2"}));
    EXPECT_EQ(at("a::X", "b::X x"), (Targets{"? f.hpp:2", "? main.cpp:2"}));
    // Names, defaults, spaces and a `const` of the value itself change nothing.
    EXPECT_EQ(at("const char *text = nullptr", "const char* /* s */ s"), Targets{"main.cpp:2"});
    EXPECT_EQ(at("int", "const int n"), Targets{"main.cpp:2"});
    EXPECT_EQ(at("int, /* note */ int = 1", "int a, int b"), Targets{"main.cpp:2"});
    EXPECT_EQ(at("int (*call)(int a)", "int (*other)(int)"), Targets{"main.cpp:2"});
    EXPECT_EQ(at("const T (&list)[4]", "const T (&l)[4]"), Targets{"main.cpp:2"});
}

// A class is never overloaded: this file's definition is the one meant.
TEST(CppOverloads, AClassDeclaredInAHeaderIsThisFilesClass) {
    EXPECT_EQ(targets({{"w.hpp", "#pragma once\nstruct W;\n"},
                       {"main.cpp", "#include \"w.hpp\"\nstruct W {};\nvoid run() { W w; }\n"}}),
              Targets{"main.cpp:2"});
}

// `using Void = void; void f(Void);` takes none.
TEST(CppOverloads, ALoneTypeNameMayBeVoid) {
    EXPECT_EQ(targets_in("using Void = void;\nvoid f(Void);\nvoid f(int, int);\n"
                         "void run() { f(); }\n"),
              Targets{"main.cpp:2"});
    EXPECT_EQ(targets_in("void f(V);\nvoid f(V, int);\nvoid run() { f(v); }\n"),
              Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in("void f(V v);\nvoid f();\nvoid run() { f(); }\n"), Targets{"main.cpp:2"});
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
        return targets({{"use.hpp", "using a::f;\n"},
                        {"main.cpp", "namespace a { void f() {} }\n#include \"use.hpp\"\n"
                                     "namespace a { void f(int) {} }\n#include \"use.hpp\"\n"
                                     "void run() { " +
                                         body + " }\n"}});
    };
    EXPECT_EQ(with("f();"), Targets{"main.cpp:1"});
    EXPECT_EQ(with("f(1);"), Targets{"main.cpp:3"});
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
    // The `#if` adds to the one parameter that is always there.
    const std::string f = "void f(int\n#if X\n, int\n#endif\n);\n";
    EXPECT_EQ(targets_in(f + "void run() { f(); }\n"), Targets{"? main.cpp:1"});
    EXPECT_EQ(targets_in(f + "void f();\nvoid run() { f(); }\n"), Targets{"main.cpp:6"});
    EXPECT_EQ(targets_in(f + "void run() { f(1, 2); }\n"), Targets{"main.cpp:1"});
    // A `#` in a comment or a literal is no directive.
    for (const std::string one : {"int /* # */", "char c = '#'"}) {
        EXPECT_EQ(targets_in("void f(" + one + ");\nvoid f(int, int);\nvoid run() { f(1, 2); }\n"),
                  Targets{"main.cpp:2"})
            << one;
    }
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
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"f.hpp", "#pragma once\nvoid f(int, int);\n"},
                   {"main.cpp", "#include \"f.hpp\"\nvoid run() { f(1); }\n"}});
    const std::string certain_edge = "main.cpp:run -calls[resolved]-> f.hpp:f";
    EXPECT_EQ(test::reference_edges(g).find(certain_edge), std::string::npos);
    test::feed(g, "f.hpp", "#pragma once\nvoid f(int, int = 1);\n");
    g.settle();
    EXPECT_NE(test::reference_edges(g).find(certain_edge), std::string::npos)
        << test::reference_edges(g);
}

// Known limit (docs/analysis/known-limits.md): the overload that takes `v` is the macro's.
TEST(CppOverloads, PinnedAMemberAMacroMakesIsNotSeen) {
    EXPECT_EQ(targets_in("struct M {\n"
                         "  MOCK(int, put, (const void*, int));\n"
                         "  int put(const char* s, int n) {\n"
                         "    const void* v = s;\n"
                         "    return put(v, n);\n"
                         "  }\n"
                         "};\n",
                         "main.cpp:M::put"),
              Targets{"main.cpp:3"});
}

} // namespace
