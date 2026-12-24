// Inheritance no compiler accepts but an editor sees while someone types:
// resolution ends, whatever a class names as its base, in every language with
// an implicit receiver or a class scope.
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

using Files = std::map<std::string, std::string>;

struct Case {
    const char* what;
    Files files;
};

/// Loads, then resolves once more with each file edited: no path may recurse
/// for ever, first time or incrementally.
void expect_ends(const std::vector<Case>& cases) {
    for (const auto& [what, files] : cases) {
        SCOPED_TRACE(what);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        EXPECT_FALSE(g.dump_edges().empty());
        for (const auto& [path, text] : files) {
            test::feed(g, path, text + "\n");
            g.settle();
        }
        CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(fresh, files);
        EXPECT_EQ(test::reference_edges(g), test::reference_edges(fresh));
    }
}

TEST(ResolveInheritance, CppCyclesEnd) {
    expect_ends({
        {"one file",
         {{"a.cpp", "struct B;\nstruct A : B { void f() { g(); T t; } };\n"
                    "struct B : A { void h() { g(); T t; } };\n"}}},
        {"two files",
         {{"a.hpp", "#include \"b.hpp\"\nstruct A : B { void f() { g(); T t; } };\n"},
          {"b.hpp", "#include \"a.hpp\"\nstruct B : A { void h() { g(); T t; } };\n"}}},
        {"itself", {{"a.cpp", "struct A : A { void f() { g(); A a; a.g(); } };\n"}}},
        {"a base named like a member",
         {{"a.cpp", "struct Base { void go(); };\n"
                    "struct A : Base { struct Base {}; void f() { go(); Base b; } };\n"}}},
        {"a base inside the class it derives",
         {{"a.cpp", "struct A : A::B { struct B : A { void f() { g(); C c; } }; };\n"}}},
        {"nested classes deriving from each other's members",
         {{"a.cpp", "struct X : Y::I { struct I : Y::J {}; void f() { g(); } };\n"
                    "struct Y : X::I { struct J : X::I {}; struct I : X::K {}; };\n"}}},
    });
}

TEST(ResolveInheritance, JavaCyclesEnd) {
    expect_ends({
        {"one file",
         {{"A.java", "class A extends B { void f() { g(); T t; } }\n"
                     "class B extends A { void h() { g(); T t; } }\n"}}},
        {"two files",
         {{"A.java", "class A extends B { void f() { g(); T t; } }\n"},
          {"B.java", "class B extends A { void h() { g(); T t; } }\n"}}},
        {"itself", {{"A.java", "class A extends A { void f() { g(); new A().g(); } }\n"}}},
        {"a base named like a member",
         {{"A.java", "class Base { void go() {} }\n"
                     "class A extends Base { class Base {} void f() { go(); Base b; } }\n"}}},
    });
}

TEST(ResolveInheritance, OtherLanguagesCyclesEnd) {
    expect_ends({
        {"python",
         {{"a.py", "class A(B):\n    def f(self):\n        self.g()\n"
                   "class B(A):\n    def h(self):\n        self.g()\n"}}},
        {"kotlin",
         {{"a.kt", "open class A : B() { fun f() { g() } }\n"
                   "open class B : A() { fun h() { g() } }\n"}}},
        {"csharp",
         {{"a.cs", "class A : B { void F() { G(); } }\n"
                   "class B : A { void H() { G(); } }\n"}}},
        {"swift",
         {{"a.swift", "class A: B { func f() { g() } }\n"
                      "class B: A { func h() { g() } }\n"}}},
        {"php",
         {{"a.php", "<?php class A extends B { function f() { $this->g(); } }\n"
                    "class B extends A { function h() { $this->g(); } }\n"}}},
        {"ruby",
         {{"a.rb", "class A < B\n  def f\n    g\n  end\nend\n"
                   "class B < A\n  def h\n    g\n  end\nend\n"}}},
    });
}

TEST(ResolveInheritance, CppMembersComeFromTheNamedBase) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"base.hpp", "struct Base { void go(); };\n"},
                   {"a.cpp", "#include \"base.hpp\"\n"
                             "struct A : Base { struct Base {}; void f() { go(); } };\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("a.cpp:A -extends[resolved]-> base.hpp:Base\n"), std::string::npos)
        << edges;
    EXPECT_NE(edges.find("a.cpp:A::f -calls[resolved]-> base.hpp:Base::go\n"), std::string::npos)
        << edges;
}

/// A member's only declaration and its definition here are one function: the
/// call goes to the definition. Two declarations are an overload set.
TEST(ResolveInheritance, CppMemberCallReachesItsDefinitionInTheSameFile) {
    const auto calls = [](const std::string& members) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"a.hpp", "namespace n { class C { void go(); " + members + " }; }\n"},
                       {"a.cpp", "#include \"a.hpp\"\nnamespace n {\n"
                                 "void C::go() { step(1); }\nvoid C::step(int) {}\n}\n"}});
        return test::reference_edges(g);
    };
    EXPECT_EQ(calls("void step(int);"), "a.cpp -imports[resolved]-> a.hpp\n"
                                        "a.cpp:n::C::go -calls[resolved]-> a.cpp:n::C::step\n"
                                        "a.cpp:n::C::go -defines[resolved]-> a.hpp:n::C::go\n"
                                        "a.cpp:n::C::go -references[resolved]-> a.hpp:n::C\n"
                                        "a.cpp:n::C::step -defines[resolved]-> a.hpp:n::C::step\n"
                                        "a.cpp:n::C::step -references[resolved]-> a.hpp:n::C\n");
    EXPECT_EQ(calls("void step(int); void step(long);").find("-calls["), std::string::npos);
}

/// `step()` and `step(int)`: the argument count leaves one, here its definition.
TEST(ResolveInheritance, CppMemberCallReachesTheOverloadThatFits) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"a.hpp", "namespace n { class C { void go(); void step(); void step(int); }; }\n"},
                {"a.cpp", "#include \"a.hpp\"\nnamespace n {\n"
                          "void C::go() { step(); }\nvoid C::step() {}\n}\n"}});
    EXPECT_EQ(test::reference_edges(g), "a.cpp -imports[resolved]-> a.hpp\n"
                                        "a.cpp:n::C::go -calls[resolved]-> a.cpp:n::C::step\n"
                                        "a.cpp:n::C::go -defines[resolved]-> a.hpp:n::C::go\n"
                                        "a.cpp:n::C::go -references[resolved]-> a.hpp:n::C\n"
                                        "a.cpp:n::C::step -defines[resolved]-> a.hpp:n::C::step\n"
                                        "a.cpp:n::C::step -references[resolved]-> a.hpp:n::C\n");
}

TEST(ResolveInheritance, CppMemberCallReachesItsDefinitionInTheClasssOwnFile) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"a.cpp", "class C { void go() { step(); } void step(); };\nvoid C::step() {}\n"}});
    EXPECT_EQ(test::reference_edges(g), "a.cpp:C::go -calls[resolved]-> a.cpp:C::step\n"
                                        "a.cpp:C::step -defines[resolved]-> a.cpp:C::step\n"
                                        "a.cpp:C::step -references[resolved]-> a.cpp:C\n");
}

/// `C(1)` inside C names C, whose constructor is no second function.
TEST(ResolveInheritance, CppConstructingTheClassInsideItselfIsCertain) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.hpp", "class C { static C make(); explicit C(int n) {} };\n"},
                   {"a.cpp", "#include \"a.hpp\"\nC C::make() { return C(1); }\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_EQ(edges.find("_candidate"), std::string::npos) << edges;
    EXPECT_NE(edges.find("a.cpp:C::make -calls[resolved]-> a.hpp:C"), std::string::npos) << edges;
}

/// Inside a class its own name is that class, whatever else has the name.
TEST(ResolveInheritance, CppClassNameInsideItselfIsTheClass) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"dir.hpp", "#ifdef _WIN32\nusing Dir = int;\n#else\n"
                               "class Dir { Dir(const Dir& other); };\n#endif\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("-references[resolved]-> dir.hpp:Dir\n"), std::string::npos) << edges;
    EXPECT_EQ(edges.find("_candidate"), std::string::npos) << edges;
}

} // namespace
