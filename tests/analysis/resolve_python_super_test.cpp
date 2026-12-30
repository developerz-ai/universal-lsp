// `super().f()` in Python is the next class's f in the order Python looks (C3), of the class it
// is written in and of every class built on that. Where those orders lead to two, or a class
// that is not here comes first, it is a guess, and never the method it stands in.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <sstream>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges_of(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// What `super().<name>` in `caller` leads to: "Base.save", "Base.save?" for a guess.
std::string next(const std::string& edges, const std::string& caller, const std::string& name) {
    std::string out;
    std::istringstream lines(edges);
    for (std::string line; std::getline(lines, line);) {
        const auto to = line.rfind(':');
        if (line.find(":" + caller + " -calls") == std::string::npos ||
            !line.ends_with("." + name)) {
            continue;
        }
        out += (out.empty() ? "" : " ") + line.substr(to + 1) +
               (line.find("-calls[resolved]->") == std::string::npos ? "?" : "");
    }
    return out;
}

std::string cls(const std::string& head, const std::string& method = "") {
    return "class " + head + ":\n" +
           (method.empty() ? std::string("    pass\n")
                           : "    def " + method + "(self):\n        super()." + method + "()\n");
}

const std::string kBase = "class Base:\n    def save(self): ...\n";
const std::string kOther = "class Other:\n    def save(self): ...\n";

TEST(PythonSuper, IsTheBasesMethodNotTheOneItStandsIn) {
    const auto edges =
        edges_of({{"base.py", kBase + kOther},
                  {"child.py", "from base import Base\n" + cls("Child(Base)", "save") +
                                   cls("Grand(Child)", "save")}});
    EXPECT_EQ(next(edges, "Child.save", "save"), "Base.save") << edges;
    EXPECT_EQ(next(edges, "Grand.save", "save"), "Child.save") << edges;
}

TEST(PythonSuper, WithTheClassWrittenOutIsTheSame) {
    const auto text = [](const std::string& from) {
        return kBase + "class Mid(Base):\n    def save(self): ...\n" +
               "class Child(Mid):\n    def save(self):\n        super(" + from + ", self).save()\n";
    };
    EXPECT_EQ(next(edges_of({{"a.py", text("Child")}}), "Child.save", "save"), "Mid.save");
    // Past another class it starts elsewhere: a guess, and Mid's is not left out.
    EXPECT_NE(next(edges_of({{"a.py", text("Mid")}}), "Child.save", "save").find("Base.save?"),
              std::string::npos);
}

TEST(PythonSuper, GoesPastBasesThatDoNotHaveIt) {
    const auto edges =
        edges_of({{"a.py", kOther + kBase + cls("Empty(Base)") + cls("Child(Empty)", "save") +
                               cls("Plain(object)", "save")}});
    EXPECT_EQ(next(edges, "Child.save", "save"), "Base.save") << edges;
    // Nothing above has one: whatever it is, it is not its own.
    EXPECT_EQ(next(edges, "Plain.save", "save").find("Plain.save"), std::string::npos) << edges;
}

TEST(PythonSuper, SeveralBasesAreAskedInPythonsOrder) {
    // Child, Left, Right, Top: Right's comes before Top's, though Left is a Top.
    const std::string diamond = "class Top:\n    def save(self): ...\n" + cls("Left(Top)") +
                                "class Right(Top):\n    def save(self): ...\n" +
                                cls("Child(Left, Right)", "save");
    EXPECT_EQ(next(edges_of({{"a.py", diamond}}), "Child.save", "save"), "Right.save");
}

// A mixin's `super()` is a class that is no base of the mixin.
TEST(PythonSuper, WhatIsBuiltOnTheClassCanPutAnotherNext) {
    const std::string base = "class Base:\n    def save(self): ...\n" + cls("Child(Base)", "save");
    EXPECT_EQ(next(edges_of({{"a.py", base}}), "Child.save", "save"), "Base.save");
    // One base after another moves nothing.
    EXPECT_EQ(
        next(edges_of({{"a.py", base}, {"b.py", "from a import Child\n" + cls("Sub(Child)")}}),
             "Child.save", "save"),
        "Base.save");
    // Both(Child, Side): Child, Side, Base.
    const std::string side = "class Side(Base):\n    def save(self): ...\n";
    for (const std::string import :
         {"from a import Base, Child\n", "from a import Base, Child as C\n"}) {
        const std::string child = import.find(" as ") == std::string::npos ? "Child" : "C";
        const auto edges =
            edges_of({{"a.py", base}, {"b.py", import + side + cls("Both(" + child + ", Side)")}});
        EXPECT_EQ(next(edges, "Child.save", "save"), "Base.save? Side.save?") << edges;
    }
}

TEST(PythonSuper, AMixinOnItsOwnIsAGuess) {
    const auto edges =
        edges_of({{"a.py", kBase + cls("Mixin", "save") + cls("Both(Mixin, Base)")}});
    EXPECT_EQ(next(edges, "Mixin.save", "save"), "Base.save?") << edges;
}

TEST(PythonSuper, AClassThatIsNotHereMayHaveIt) {
    const std::string head = "import ext\n" + kBase;
    const auto child = [&](const std::string& bases) {
        return next(edges_of({{"a.py", head + cls("Child(" + bases + ")", "save")}}), "Child.save",
                    "save");
    };
    EXPECT_EQ(child("ext.Mixin, Base"), "Base.save?");
    // Another project's class is built on none of this one's: Base stands before it.
    EXPECT_EQ(child("Base, ext.Mixin"), "Base.save");
    EXPECT_EQ(child("Base, Exception"), "Base.save");
    // One nobody told of may be.
    EXPECT_EQ(
        next(edges_of({{"a.py", "from ext import *\n" + kBase + cls("Child(Base, Gone)", "save")}}),
             "Child.save", "save"),
        "Base.save?");
}

// So many have the name that the name alone says nothing: the base does, as a guess too.
TEST(PythonSuper, OfABaseThatIsAGuessIsWhatThatHas) {
    Files files{{"a.py", kBase}};
    for (int k = 0; k < 40; ++k) {
        files["other" + std::to_string(k) + ".py"] = kOther;
    }
    files["use.py"] = "try:\n    from a import Base\nexcept ImportError:\n    Base = object\n" +
                      cls("Child(Base)", "save");
    EXPECT_EQ(next(edges_of(files), "Child.save", "save"), "Base.save?");
}

TEST(PythonSuper, WhatPythonRefusesEndsInAGuess) {
    const auto edges = edges_of({{"a.py", kBase + cls("A(B)", "save") + cls("B(A)", "save") +
                                              cls("X(Base)") + cls("Y(Base, X)", "save")}});
    EXPECT_EQ(edges.find("-calls[resolved]"), std::string::npos) << edges;
}

// Who is built on the class is in a file that nothing here imports.
TEST(PythonSuper, ASubclassThatComesOrGoesReachesTheCaller) {
    const Files base{{"a.py", kBase + cls("Child(Base)", "save")}};
    auto more = base;
    more["b.py"] = "from a import Base, Child\nclass Side(Base):\n    def save(self): ...\n" +
                   cls("Both(Child, Side)");
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, base);
    test::feed(g, "b.py", more["b.py"]);
    g.settle();
    EXPECT_EQ(test::reference_edges(g), edges_of(more));
    EXPECT_EQ(next(test::reference_edges(g), "Child.save", "save"), "Base.save? Side.save?");
    g.remove("b.py");
    g.settle();
    EXPECT_EQ(test::reference_edges(g), edges_of(base));
    EXPECT_EQ(next(test::reference_edges(g), "Child.save", "save"), "Base.save");
}

// The same in every language that writes `super`: with nothing found above, any method of the
// name may be meant but the one it stands in.
TEST(SuperCalls, AreNeverTheirOwnMethod) {
    const std::map<std::string, std::string> texts{
        {"a.ts", "class A extends Gone { save(): void { super.save(); } }\n"
                 "class B { save(): void {} }\n"},
        {"A.java", "class A extends Gone { void save() { super.save(); } }\n"
                   "class B { void save() {} }\n"},
        {"a.kt", "class A : Gone() {\n    override fun save() { super.save() }\n}\n"
                 "class B {\n    fun save() {}\n}\n"},
        {"a.swift", "class A: Gone {\n    override func save() { super.save() }\n}\n"
                    "class B {\n    func save() {}\n}\n"}};
    for (const auto& [file, text] : texts) {
        const auto edges = edges_of({{file, text}});
        EXPECT_EQ(next(edges, "A.save", "save"), "B.save?") << file << "\n" << edges;
    }
}

} // namespace
