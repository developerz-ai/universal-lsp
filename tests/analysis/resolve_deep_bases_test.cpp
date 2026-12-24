// A member inherited from far up is found as one from the class above is: what bounds a lookup
// over bases is that each class is asked once, not how many there are. Past what anybody writes
// (resolve::kDeepestBase) the answer is a guess, never a wrong class's member.
#include "project.hpp"
#include "small_stack.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges_of(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

bool has(const std::string& edges, const std::string& line) {
    return edges.find(line + "\n") != std::string::npos;
}

std::string n(int i) {
    return std::to_string(i);
}

/// `m0.py` .. : A0 has `hit`, each class after it is a subclass in a file of its own that calls it.
Files python_chain(int classes,
                   const std::string& first = "class A0:\n    def hit(self): return 1\n") {
    Files files{{"m0.py", first}};
    for (int i = 1; i < classes; ++i) {
        files["m" + n(i) + ".py"] = "from m" + n(i - 1) + " import A" + n(i - 1) + "\n\nclass A" +
                                    n(i) + "(A" + n(i - 1) + "):\n    def use" + n(i) +
                                    "(self):\n        return self.hit()\n";
    }
    return files;
}

TEST(DeepBases, PythonFindsAMemberHoweverFarUpItIs) {
    const auto edges = edges_of(python_chain(20));
    for (int i = 1; i < 20; ++i) {
        EXPECT_TRUE(has(edges, "m" + n(i) + ".py:A" + n(i) + ".use" + n(i) +
                                   " -calls[resolved]-> m0.py:A0.hit"))
            << i << "\n"
            << edges;
    }
}

// The one class between that is not here may have the member itself.
TEST(DeepBases, ABaseThatIsNotHereLeavesItAGuess) {
    auto files = python_chain(12);
    files["m6.py"] = "from gone import Base\nfrom m5 import A5\n\nclass A6(Base, A5):\n    pass\n";
    const auto edges = edges_of(files);
    EXPECT_TRUE(has(edges, "m5.py:A5.use5 -calls[resolved]-> m0.py:A0.hit")) << edges;
    EXPECT_FALSE(has(edges, "m11.py:A11.use11 -calls[resolved]-> m0.py:A0.hit")) << edges;
    EXPECT_NE(edges.find("m11.py:A11.use11 -calls_candidate["), std::string::npos) << edges;
}

struct Chain {
    std::string language;
    std::string file;
    std::string first;                      // T0, which has `hit`
    std::function<std::string(int)> next;   // T<i>, a T<i - 1>
    std::function<std::string(int)> caller; // calls `hit` on a T<i>, in `go`
    std::string separator = ".";
};

const std::vector<Chain>& chains() {
    static const std::vector<Chain> all{
        {"java", "A.java", "class T0 { void hit() {} }\n",
         [](int i) { return "class T" + n(i) + " extends T" + n(i - 1) + " {}\n"; },
         [](int i) { return "class U { void go(T" + n(i) + " t) { t.hit(); } }\n"; }},
        {"kotlin", "a.kt", "open class T0 {\n    fun hit() {}\n}\n",
         [](int i) { return "open class T" + n(i) + " : T" + n(i - 1) + "()\n"; },
         [](int i) { return "class U {\n    fun go(t: T" + n(i) + ") { t.hit() }\n}\n"; }},
        {"swift", "a.swift", "class T0 {\n    func hit() {}\n}\n",
         [](int i) { return "class T" + n(i) + ": T" + n(i - 1) + " {}\n"; },
         [](int i) { return "class U {\n    func go(t: T" + n(i) + ") { t.hit() }\n}\n"; }},
        {"typescript", "a.ts", "class T0 { hit(): void {} }\n",
         [](int i) { return "class T" + n(i) + " extends T" + n(i - 1) + " {}\n"; },
         [](int i) { return "class U { go(t: T" + n(i) + ") { t.hit(); } }\n"; }},
        {"csharp", "a.cs", "class T0 { public void Hit() {} }\n",
         [](int i) { return "class T" + n(i) + " : T" + n(i - 1) + " {}\n"; },
         [](int i) { return "class U { void go(T" + n(i) + " t) { t.Hit(); } }\n"; }},
        {"cpp", "a.cpp", "struct T0 { void hit(); };\n",
         [](int i) { return "struct T" + n(i) + " : T" + n(i - 1) + " {};\n"; },
         [](int i) { return "struct U { void go(T" + n(i) + " t) { t.hit(); } };\n"; }, "::"}};
    return all;
}

TEST(DeepBases, EveryLanguageAsksAllTheWayUp) {
    for (const auto& c : chains()) {
        for (const int classes : {3, 7, 30}) {
            std::string text = c.first;
            for (int i = 1; i < classes; ++i) {
                text += c.next(i);
            }
            text += c.caller(classes - 1);
            const auto edges = edges_of({{c.file, text}});
            const std::string hit = c.language == "csharp" ? "Hit" : "hit";
            EXPECT_TRUE(has(edges, c.file + ":U" + c.separator + "go -calls[resolved]-> " + c.file +
                                       ":T0" + c.separator + hit))
                << c.language << " " << classes << "\n"
                << edges;
        }
    }
}

// Broken source: each class is its own ancestor. No member is there, and the walk ends.
TEST(DeepBases, ACycleOfManyEnds) {
    std::string text;
    for (int i = 0; i < 40; ++i) {
        text += "class C" + n(i) + "(C" + n((i + 1) % 40) + ", C" + n((i + 7) % 40) +
                "):\n    def go" + n(i) + "(self):\n        self.hit()\n";
    }
    const auto edges = edges_of({{"a.py", text}});
    EXPECT_EQ(edges.find("-calls"), std::string::npos) << edges;
}

// No hierarchy is this deep. It costs a guess, not the stack of a worker.
TEST(DeepBases, AChainNobodyWritesEndsInAGuess) {
    std::string text = "class T0:\n    def hit(self): ...\n";
    for (int i = 1; i < 2000; ++i) {
        text += "class T" + n(i) + "(T" + n(i - 1) + "):\n    pass\n";
    }
    text += "class U(T1999):\n    def go(self):\n        self.hit()\n";
    text += "class Near(T40):\n    def go(self):\n        self.hit()\n";
    std::string edges;
    test::on_a_stack_of(std::size_t{1} << 20U, [&] { edges = edges_of({{"a.py", text}}); });
    EXPECT_FALSE(has(edges, "a.py:U.go -calls[resolved]-> a.py:T0.hit"));
    EXPECT_TRUE(has(edges, "a.py:Near.go -calls[resolved]-> a.py:T0.hit"));
}

// What a class far up gains or loses reaches who asked it, as a base next to it does.
TEST(DeepBases, ASaveFarUpReachesTheCaller) {
    auto files = python_chain(12);
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    files["m4.py"] = "from m3 import A3\n\nclass A4(A3):\n    def hit(self): return 2\n";
    test::feed(g, "m4.py", files["m4.py"]);
    g.settle();
    const auto edges = test::reference_edges(g);
    EXPECT_EQ(edges, edges_of(files));
    EXPECT_TRUE(has(edges, "m11.py:A11.use11 -calls[resolved]-> m4.py:A4.hit")) << edges;
}

} // namespace
