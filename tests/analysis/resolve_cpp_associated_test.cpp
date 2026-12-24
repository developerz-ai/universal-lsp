// Which namespaces a call's arguments bring in (C++ [basic.lookup.argdep]): a function in view
// is the one meant only when no other can be.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::Targets;
using test::targets;
using test::targets_in;

/// A `g` in view that takes one argument, and one in `N`, whose `T` may be the argument's type.
const std::string kBoth = "namespace N {\nstruct T {\n};\nvoid g(T);\n}\nvoid g(int);\n";
const Targets kEither{"? main.cpp:4", "? main.cpp:6"};

TEST(CppAssociated, TheTypeAParameterDefaultsTo) {
    // `Box<>` is a `Box<N::T>`.
    const std::string box = "template <class V = N::T> struct Box {};\n";
    EXPECT_EQ(targets_in(kBoth + box + "void run() { Box<> b; g(b); }\n"),
              (Targets{"? main.cpp:4", "? main.cpp:6", "main.cpp:7"}));
}

TEST(CppAssociated, ADefaultThatIsNotUsedBringsInNothing) {
    const std::string box = "template <class V = N::T> struct Box {};\n";
    const auto spelled = targets_in(kBoth + box + "void run() { Box<int> b; g(b); }\n");
    EXPECT_EQ(spelled, (Targets{"main.cpp:6", "main.cpp:7"}));
    // The type of a value parameter associates nothing, defaulted or not.
    const std::string value = "namespace N { inline T one; }\n"
                              "template <const N::T* V = &N::one> struct Box {};\n";
    EXPECT_EQ(targets_in(kBoth + value + "void run() { Box<> b; g(b); }\n"),
              (Targets{"main.cpp:6", "main.cpp:8"}));
}

TEST(CppAssociated, ADefaultMayBeSaidByADeclaration) {
    const std::string box = "template <class V, class W = N::T> struct Box;\n"
                            "template <class V, class W> struct Box {\n};\n";
    const auto found = targets_in(kBoth + box + "void run() { Box<int> b; g(b); }\n");
    EXPECT_EQ(found, (Targets{"? main.cpp:4", "? main.cpp:6", "main.cpp:8"}));
}

TEST(CppAssociated, AnAliasIsTheTypeItStandsFor) {
    const std::string alias = "namespace app {\nusing A = N::T;\nvoid g(int, int = 0);\n}\n";
    // `app` is no namespace of `N::T`: its `g` is not asked.
    EXPECT_EQ(targets_in(kBoth + alias + "void run() { app::A a; g(a); }\n"),
              (Targets{"? main.cpp:4", "? main.cpp:6", "main.cpp:8"}));
}

/// Nobody tells the type of the argument: any of them may be called.
TEST(CppAssociated, AnArgumentOfAnUnknownTypeMayBeOfAnother) {
    for (const std::string& body :
         {std::string("struct O { N::T a; }; O o; g(o.a);"), std::string("g(made());"),
          std::string("auto x = made(); g(x);")}) {
        const auto found = targets_in(kBoth + "N::T made();\nvoid run() { " + body + " }\n");
        EXPECT_NE(std::ranges::find(found, "? main.cpp:6"), found.end()) << body;
        EXPECT_NE(std::ranges::find(found, "? main.cpp:4"), found.end()) << body;
    }
    EXPECT_EQ(targets_in(kBoth + "template <class T> void run(T t) { g(t); }\n"), kEither);
}

/// A name with more definitions than are looked at: that none of them is meant is not proven.
TEST(CppAssociated, OneOfVeryManyIsNotRuledOut) {
    std::string many;
    for (int i = 0; i < 80; ++i) {
        many += "struct S" + std::to_string(i) + " { void g(); };\n";
    }
    const auto found = targets_in(kBoth + "N::T made();\n" + many + "void run() { g(made()); }\n");
    EXPECT_NE(std::ranges::find(found, "? main.cpp:6"), found.end())
        << testing::PrintToString(found);
}

/// No other namespace has one that takes the call, or shows it: the one in view is meant.
TEST(CppAssociated, WithNoOtherTheOneInViewIsMeant) {
    EXPECT_EQ(targets_in("namespace N {\nvoid g(int, int);\n}\nvoid g(int);\nint made();\n"
                         "void run() { g(made()); }\n"),
              (Targets{"main.cpp:4", "main.cpp:5"}));
    EXPECT_EQ(targets(Files{{"n.hpp", "namespace N {\nvoid g(int);\n}\n"},
                            {"main.cpp", "void g(int);\nint made();\n"
                                         "void run() { g(made()); }\n"}}),
              (Targets{"main.cpp:1", "main.cpp:2"}));
    EXPECT_EQ(targets_in(kBoth + "void run() { g(1); }\n"), Targets{"main.cpp:6"});
}

/// The type is a library's, which no file here defines: neither is its namespace here.
TEST(CppAssociated, AnUnindexedTypeBringsInNothing) {
    EXPECT_EQ(targets_in(kBoth + "void run(QString s) { g(s); }\n"), Targets{"main.cpp:6"});
    EXPECT_EQ(targets_in(kBoth + "void run(int n, unsigned long m) { g(n); g(m); }\n"),
              Targets{"main.cpp:6"});
}

} // namespace
