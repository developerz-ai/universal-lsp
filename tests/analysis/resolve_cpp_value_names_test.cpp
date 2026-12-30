// C++: a value that is called as a class is not that class. What its type is, its declaration says
// or nothing does (resolve/receivers.cpp).
#include "cpp_targets.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using test::Files;

/// The certain calls of member `m` in `files`, as `S::m`: an edge the name
/// alone or a declared type suggests is `heuristic`, and none of them.
std::string proven(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto all = test::reference_edges(g);
    const std::string mark = "-calls[resolved]-> ";
    std::string out;
    for (auto at = all.find(mark); at != std::string::npos; at = all.find(mark, at + 1)) {
        const auto line = all.substr(at + mark.size(), all.find('\n', at) - at - mark.size());
        if (line.ends_with("::m")) {
            out += (out.empty() ? "" : " ") + line.substr(line.find(':') + 1);
        }
    }
    return out;
}

const std::string kTypes = "struct S { void m(); }; struct T { void m(); };\n";

std::string in(const std::string& code) {
    return proven({{"a.cpp", kTypes + code + "\n"}});
}

TEST(CppValueNames, AValueIsNotTheClassItIsCalledAs) {
    EXPECT_EQ(in("void f() { auto S = unknown(); S.m(); }"), "");
    EXPECT_EQ(in("void f() { auto [S, n] = unknown(); S.m(); }"), "");
    EXPECT_EQ(in("void f() { for (auto& S : unknown()) { S.m(); } }"), "");
    EXPECT_EQ(in("void f() { auto l = [](auto& S) { S.m(); }; }"), "");
    EXPECT_EQ(in("struct Desk { lib::mutex S; void f() { S.m(); this->S.m(); } };"), "");
    EXPECT_EQ(in("struct Desk : lib::base { void f() { S.m(); } };"), "");
    EXPECT_EQ(in("void f() { x.S.m(); }"), "");
    EXPECT_EQ(in("struct { void m(); } box; void f() { x.box.m(); }"), "");
    // What the class inherits is no more proven.
    EXPECT_EQ(in("struct U : S {}; void f() { auto U = unknown(); U.m(); }"), "");
}

TEST(CppValueNames, AValueWhoseTypeIsKnownIsOfThat) {
    EXPECT_EQ(in("void f(T& S) { S.m(); }"), "T::m");
    EXPECT_EQ(in("void f() { S S; S.m(); }"), "S::m");
    EXPECT_EQ(in("struct { void m(); } box; void f() { box.m(); }"), "box::m");
}

// redis-cli's `static struct config { .. } config;`, in C++: the class is hidden by the variable,
// which is of it.
TEST(CppValueNames, AVariableDeclaredWithItsClassIsOfIt) {
    EXPECT_EQ(in("struct Box { void m(); } box; void f() { box.m(); }"), "Box::m");
    EXPECT_EQ(in("struct box { void m(); } box; void f() { box.m(); }"), "box::m");
    EXPECT_EQ(in("struct box { void m(); }; box box; void f() { box.m(); }"), "box::m");
    EXPECT_EQ(in("class Bin { public: void m(); } *box; void f() { box->m(); }"), "Bin::m");
    EXPECT_EQ(in("struct Desk { struct Box { void m(); } box; void f() { box.m(); } };"),
              "Desk::Box::m");
    EXPECT_EQ(test::targets_in("struct box {\n  int n;\n} box;\nint run() { return box.n; }\n"),
              (test::Targets{"main.cpp:2", "main.cpp:3"}));
    // Known limits: a union without a name is no type, and a variable of another type than the
    // class that it is called as may be a class behind a macro, below.
    EXPECT_EQ(in("struct Chan { union { S s; int n; } any; }; void f(Chan* c) { c->any.s.m(); }"),
              "");
    EXPECT_EQ(in("struct box { void m(); }; T box; void f() { box.m(); }"), "");
}

// `class API Box;` is a variable to the grammar, and a deduction guide a function: neither hides
// the class that it names.
TEST(CppValueNames, WhatIsReadAsAValueOfTheClassHidesItNot) {
    const auto made = [](const std::string& front) {
        return test::targets({{"box.h", front},
                              {"main.cpp", "#include \"box.h\"\nclass Box {\npublic:\n"
                                           "  Box(int n);\n};\n"
                                           "void run() { auto box = Box(3); }\n"}});
    };
    EXPECT_EQ(made("class API Box;\n"), (test::Targets{"? box.h:1", "? main.cpp:2"}));
    EXPECT_EQ(test::targets_in("template <class T>\nstruct Box {\n  Box(T t);\n};\n"
                               "template <class T>\nBox(T) -> Box<T>;\n"
                               "void run() { auto box = Box(3); }\n"),
              (test::Targets{"? main.cpp:2", "? main.cpp:6"}));
}

} // namespace
