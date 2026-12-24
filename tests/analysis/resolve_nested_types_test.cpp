// A member of a type that a class, a function or a namespace declares. Inside it the name
// alone means that type, so the use is proven (types/annotate.cpp, LocalTypes): a guess it
// was, for Tier 3 kept no name of a type that is not the file's.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>

namespace {

using namespace ulsp::analysis;

struct Use {
    const char* what;
    std::map<std::string, std::string> files;
    std::string edge; // from and to, and in between how sure it is
};

void PrintTo(const Use& u, std::ostream* out) {
    *out << u.what;
}

class NestedTypes : public ::testing::TestWithParam<Use> {};

TEST_P(NestedTypes, HaveTheirMembers) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, GetParam().files);
    std::string all;
    for (const auto& e : g.dump_edges()) {
        all += e + "\n";
    }
    EXPECT_NE(all.find(GetParam().edge + "\n"), std::string::npos)
        << GetParam().what << ": " << GetParam().edge << "\n in\n"
        << all;
}

/// `body` in a class `A` that has a nested `Store`, beside a file's `Store` and another `grow`.
std::map<std::string, std::string> java(const std::string& body) {
    return {{"A.java", "class A {\n  static class Store { int size; int grow() { return size; } }\n"
                       "  Store held;\n  Store make() { return held; }\n" +
                           body + "}\n"},
            {"B.java", "class B { int grow() { return 1; } int size; }\n"}};
}

const std::string kJavaGrow = " -calls[resolved]-> A.java:A.Store.grow";

INSTANTIATE_TEST_SUITE_P(
    Java, NestedTypes,
    ::testing::Values(
        Use{"a parameter's method", java("  int run(Store s) { return s.grow(); }\n"),
            "A.java:A.run" + kJavaGrow},
        Use{"a parameter's field", java("  int run(Store s) { return s.size; }\n"),
            "A.java:A.run -reads[resolved]-> A.java:A.Store.size"},
        Use{"a new one", java("  int run() { var s = new Store(); return s.grow(); }\n"),
            "A.java:A.run" + kJavaGrow},
        Use{"a field's", java("  int run() { return held.grow(); }\n"), "A.java:A.run" + kJavaGrow},
        Use{"what a method gives", java("  int run() { return make().grow(); }\n"),
            "A.java:A.run" + kJavaGrow},
        Use{"a class of a method",
            java("  void run() { class Loc { void go() {} }\n    Loc l = new Loc(); l.go(); }\n"),
            "A.java:A.run -calls[resolved]-> A.java:A.run.Loc.go"},
        Use{"what a method of another file gives",
            {{"A.java", "class A {\n  static class Store { int grow() { return 1; } }\n"
                        "  Store make() { return null; }\n}\n"},
             {"B.java", "class B { int grow() { return 1; } }\n"},
             {"Use.java", "class Use { int run(A a) { return a.make().grow(); } }\n"}},
            "Use.java:Use.run" + kJavaGrow},
        Use{"labels over a nested enum",
            {{"Lamp.java", "class Lamp {\n  enum State { ON, OFF }\n"
                           "  State state() { return State.OFF; }\n}\n"},
             {"Mode.java", "enum Mode { ON, OFF }\n"},
             {"Use.java", "class Use {\n  int run(Lamp lamp) { return switch (lamp.state()) { "
                          "case ON -> 1; default -> 0; }; }\n}\n"}},
            "Use.java:Use.run -reads[resolved]-> Lamp.java:Lamp.State.ON"},
        // `Store` in A is A's own, and what Maker makes is not.
        Use{"the file's type of the same name",
            {{"A.java", "class Store { int grow() { return 1; } }\n"
                        "class Maker { Store make() { return new Store(); } }\n"
                        "class A {\n  static class Store { int grow() { return 2; } }\n"
                        "  int run(Maker m) { return m.make().grow(); }\n}\n"}},
            "A.java:A.run -calls[resolved]-> A.java:Store.grow"},
        // Two of one qualified name: which is not known.
        Use{"two classes of one method's name",
            java("  void run() { class Loc { void go() {} } Loc l = new Loc(); l.go(); }\n"
                 "  void run(int n) { class Loc { void go() {} } Loc l = new Loc(); l.go(); }\n"),
            "A.java:A.run -calls[heuristic]-> A.java:A.run.Loc.go"}));

INSTANTIATE_TEST_SUITE_P(
    Others, NestedTypes,
    ::testing::Values(
        Use{"C#",
            {{"A.cs", "class A {\n  class Store { public int Grow() { return 1; } }\n"
                      "  int Run(Store s) { return s.Grow(); }\n}\n"},
             {"B.cs", "class B { public int Grow() { return 1; } }\n"}},
            "A.cs:A.Run -calls[resolved]-> A.cs:A.Store.Grow"},
        Use{"C#: written by its path, in another file",
            {{"A.cs", "class A {\n  public class Store { public int Grow() { return 1; } }\n}\n"},
             {"B.cs", "class B { int Run(A.Store s) { return s.Grow(); } }\n"}},
            "B.cs:B.Run -calls[heuristic]-> A.cs:A.Store.Grow"},
        Use{"Kotlin",
            {{"A.kt", "class A {\n  class Store { fun grow(): Int { return 1 } }\n"
                      "  fun run(s: Store): Int { return s.grow() }\n}\n"},
             {"B.kt", "class B { fun grow(): Int { return 1 } }\n"}},
            "A.kt:A.run -calls[resolved]-> A.kt:A.Store.grow"},
        Use{"Swift",
            {{"A.swift", "class A {\n  class Store { func grow() -> Int { return 1 } }\n"
                         "  func run(s: Store) -> Int { return s.grow() }\n}\n"},
             {"B.swift", "class B { func grow() -> Int { return 1 } }\n"}},
            "A.swift:A.run -calls[resolved]-> A.swift:A.Store.grow"},
        Use{"TypeScript: a class of a function",
            {{"a.ts", "function run() {\n  class Store { grow() { return 1; } }\n"
                      "  const s = new Store();\n  return s.grow();\n}\n"
                      "class Other { grow() { return 1; } }\n"}},
            "a.ts:run -calls[resolved]-> a.ts:run.Store.grow"},
        Use{"TypeScript: the file's class of the same name",
            {{"a.ts", "class Store { grow() { return 1; } }\n"
                      "class Maker { make() { return new Store(); } }\n"
                      "function run(m: Maker) {\n  class Store { grow() { return 2; } }\n"
                      "  return m.make().grow();\n}\n"}},
            "a.ts:run -calls[resolved]-> a.ts:Store.grow"},
        Use{"Rust: a type of a function",
            {{"src/lib.rs", "fn run() -> i32 {\n    struct Inner { size: i32 }\n"
                            "    impl Inner { fn grow(&self) -> i32 { self.size } }\n"
                            "    let s = Inner { size: 1 };\n    s.grow()\n}\n"
                            "struct Other;\nimpl Other { fn grow(&self) -> i32 { 1 } }\n"}},
            "src/lib.rs:run -calls[resolved]-> src/lib.rs:run::Inner::grow"},
        Use{"Rust: a type of a module",
            {{"src/lib.rs", "mod m {\n    pub struct Store;\n"
                            "    impl Store { pub fn grow(&self) -> i32 { 1 } }\n"
                            "    pub fn run(s: Store) -> i32 { s.grow() }\n}\n"
                            "struct Other;\nimpl Other { fn grow(&self) -> i32 { 1 } }\n"}},
            "src/lib.rs:m::run -calls[resolved]-> src/lib.rs:m::Store::grow"},
        Use{"Go: a type of a function",
            {{"go.mod", "module ex\n\ngo 1.22\n"},
             {"a.go", "package a\n\ntype Other struct{ size int }\n\n"
                      "func run() int {\n\ttype Inner struct{ size int }\n"
                      "\ts := Inner{}\n\treturn s.size\n}\n"}},
            "a.go:run -reads[resolved]-> a.go:run.Inner.size"}));

} // namespace
