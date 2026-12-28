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

// The class's own type stands below its use, and another file has one of the name at its top:
// a class sees its types wherever they are written.
INSTANTIATE_TEST_SUITE_P(
    BelowTheirUse, NestedTypes,
    ::testing::Values(
        Use{"Java: a parameter",
            {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Spec.java", "class Spec {\n  int run(Kit k) { return k.size(); }\n"
                           "  static class Kit { int size() { return 2; } }\n}\n"}},
            "Spec.java:Spec.run -calls[resolved]-> Spec.java:Spec.Kit.size"},
        Use{"Java: a constructor's parameter, a field of it",
            {{"Kit.java", "class Kit { int size; }\n"},
             {"Spec.java", "class Spec {\n  private Spec(Kit k) { int n = k.size; }\n"
                           "  static class Kit { int size; }\n}\n"}},
            "Spec.java:Spec.Spec -reads[resolved]-> Spec.java:Spec.Kit.size"},
        Use{"Java: what a method of the class gives another file",
            {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Spec.java", "class Spec {\n  static Kit make() { return new Kit(); }\n"
                           "  static class Kit { int size() { return 2; } }\n}\n"},
             {"Use.java", "class Use { int run() { return Spec.make().size(); } }\n"}},
            "Use.java:Use.run -calls[resolved]-> Spec.java:Spec.Kit.size"},
        Use{"Java: in an enum",
            {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Spec.java", "enum Spec {\n  A;\n  int run(Kit k) { return k.size(); }\n"
                           "  static class Kit { int size() { return 2; } }\n}\n"}},
            "Spec.java:Spec.run -calls[resolved]-> Spec.java:Spec.Kit.size"},
        Use{"C#",
            {{"Kit.cs", "class Kit { public int Size() { return 1; } }\n"},
             {"Spec.cs", "class Spec {\n  int Run(Kit k) { return k.Size(); }\n"
                         "  class Kit { public int Size() { return 2; } }\n}\n"}},
            "Spec.cs:Spec.Run -calls[resolved]-> Spec.cs:Spec.Kit.Size"},
        Use{"Kotlin",
            {{"Kit.kt", "class Kit { fun size(): Int { return 1 } }\n"},
             {"Spec.kt", "class Spec {\n  fun run(k: Kit): Int { return k.size() }\n"
                         "  class Kit { fun size(): Int { return 2 } }\n}\n"}},
            "Spec.kt:Spec.run -calls[resolved]-> Spec.kt:Spec.Kit.size"},
        Use{"Kotlin: the companion's",
            {{"Kit.kt", "class Kit { fun size(): Int { return 1 } }\n"},
             {"Spec.kt", "class Spec {\n  fun run(k: Kit): Int { return k.size() }\n"
                         "  companion object { class Kit { fun size(): Int { return 2 } } }\n}\n"}},
            "Spec.kt:Spec.run -calls[resolved]-> Spec.kt:Spec.Kit.size"},
        Use{"Swift",
            {{"Kit.swift", "class Kit { func size() -> Int { return 1 } }\n"},
             {"Spec.swift", "class Spec {\n  func run(k: Kit) -> Int { return k.size() }\n"
                            "  class Kit { func size() -> Int { return 2 } }\n}\n"}},
            "Spec.swift:Spec.run -calls[resolved]-> Spec.swift:Spec.Kit.size"}));

const std::string kJavaBase = "class Base { static class Kit { int size() { return 2; } } }\n";

/// 200 classes of 200 packages, each with a `Kit`, beside the two that `Spec` may mean.
std::map<std::string, std::string> crowd() {
    std::map<std::string, std::string> files{
        {"Kit.java", "class Kit { int size() { return 1; } }\n"},
        {"Base.java", kJavaBase},
        {"Spec.java", "class Spec extends Base { int run(Kit k) { return k.size(); } }\n"}};
    for (int i = 0; i < 200; ++i) {
        const auto package = "q" + std::to_string(i);
        files[package + "/C.java"] =
            "package " + package + ";\nclass C { static class Kit { int size() { return 0; } } }\n";
    }
    return files;
}

// A class sees the types of its bases before the package's, and a value of one has its members:
// the type is looked up where the file writes it (types/places.hpp).
INSTANTIATE_TEST_SUITE_P(
    OfABase, NestedTypes,
    ::testing::Values(
        Use{"Java: the name",
            {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Base.java", kJavaBase},
             {"Spec.java", "class Spec extends Base { int run(Kit k) { return k.size(); } }\n"}},
            "Spec.java:Spec.run -references[resolved]-> Base.java:Base.Kit"},
        Use{"Java: a member",
            {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Base.java", kJavaBase},
             {"Spec.java", "class Spec extends Base { int run(Kit k) { return k.size(); } }\n"}},
            "Spec.java:Spec.run -calls[resolved]-> Base.java:Base.Kit.size"},
        // The one type of the name there is: nothing else can be meant.
        Use{"Java: a member, and no other type of the name",
            {{"Base.java", kJavaBase},
             {"Spec.java", "class Spec extends Base { int run(Kit k) { return k.size(); } }\n"}},
            "Spec.java:Spec.run -calls[resolved]-> Base.java:Base.Kit.size"},
        Use{"Java: a member, in one file",
            {{"Spec.java",
              kJavaBase + "class Spec extends Base { int run(Kit k) { return k.size(); } }\n"}},
            "Spec.java:Spec.run -calls[resolved]-> Spec.java:Base.Kit.size"},
        Use{"Java: a name of more types than are looked through", crowd(),
            "Spec.java:Spec.run -calls[resolved]-> Base.java:Base.Kit.size"},
        // `Helper` stands outside `Spec`: its `Kit` is the package's.
        Use{"Java: named in another class of the file",
            {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Base.java", kJavaBase},
             {"Spec.java",
              "class Helper { Kit make() { return new Kit(); } }\n"
              "class Spec extends Base { int run(Helper h) { return h.make().size(); } }\n"}},
            "Spec.java:Helper.make -references[resolved]-> Kit.java:Kit"},
        Use{"Java: the class's own is nearer",
            {{"Base.java", kJavaBase},
             {"Spec.java", "class Spec extends Base {\n  int run(Kit k) { return k.size(); }\n"
                           "  static class Kit { int size() { return 3; } }\n}\n"}},
            "Spec.java:Spec.run -calls[resolved]-> Spec.java:Spec.Kit.size"},
        Use{"Java: a private one is not inherited",
            {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Base.java",
              "class Base { private static class Kit { int size() { return 2; } } }\n"},
             {"Spec.java", "class Spec extends Base { int run(Kit k) { return k.size(); } }\n"}},
            "Spec.java:Spec.run -calls[resolved]-> Kit.java:Kit.size"},
        // What follows is what javac 27 and kotlinc 2.5 compile it as.
        Use{"Java: one of another package is not, unless it says so",
            {{"p1/Base.java",
              "package p1;\npublic class Base { static class Kit { int size() { return 1; } } }\n"},
             {"p2/Kit.java", "package p2;\nclass Kit { int size() { return 2; } }\n"},
             {"p2/Spec.java", "package p2;\nimport p1.Base;\nclass Spec extends Base {\n"
                              "  int run(Kit k) { return k.size(); }\n}\n"}},
            "p2/Spec.java:Spec.run -calls[resolved]-> p2/Kit.java:Kit.size"},
        Use{"Java: a protected one of another package",
            {{"p1/Base.java",
              "package p1;\npublic class Base {\n"
              "  protected static class Kit { public int size() { return 1; } }\n}\n"},
             {"p2/Kit.java", "package p2;\nclass Kit { int size() { return 2; } }\n"},
             {"p2/Spec.java", "package p2;\nimport p1.Base;\nclass Spec extends Base {\n"
                              "  int run(Kit k) { return k.size(); }\n}\n"}},
            "p2/Spec.java:Spec.run -references[resolved]-> p1/Base.java:Base.Kit"},
        Use{"Java: an interface's is public without a word",
            {{"p1/Port.java", "package p1;\npublic interface Port {\n"
                              "  class Kit { public int size() { return 1; } }\n}\n"},
             {"p2/Kit.java", "package p2;\nclass Kit { int size() { return 2; } }\n"},
             {"p2/Spec.java", "package p2;\nimport p1.Port;\nclass Spec implements Port {\n"
                              "  int run(Kit k) { return k.size(); }\n}\n"}},
            "p2/Spec.java:Spec.run -references[resolved]-> p1/Port.java:Port.Kit"},
        Use{"Java: another class's is not",
            {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Base.java", kJavaBase},
             {"Spec.java", "class Spec { int run(Kit k) { return k.size(); } }\n"}},
            "Spec.java:Spec.run -calls[resolved]-> Kit.java:Kit.size"},
        Use{"C#",
            {{"Kit.cs", "class Kit { public int Size() { return 1; } }\n"},
             {"Base.cs", "class Base { public class Kit { public int Size() { return 2; } } }\n"},
             {"Spec.cs", "class Spec : Base { int Run(Kit k) { return k.Size(); } }\n"}},
            "Spec.cs:Spec.Run -calls[resolved]-> Base.cs:Base.Kit.Size"},
        Use{"C#: one with no access level is private",
            {{"Kit.cs", "class Kit { public int Size() { return 1; } }\n"},
             {"Base.cs", "class Base { class Kit { public int Size() { return 2; } } }\n"},
             {"Spec.cs", "class Spec : Base { int Run(Kit k) { return k.Size(); } }\n"}},
            "Spec.cs:Spec.Run -calls[resolved]-> Kit.cs:Kit.Size"},
        Use{"Kotlin",
            {{"Kit.kt", "class Kit { fun size(): Int { return 1 } }\n"},
             {"Base.kt", "open class Base { class Kit { fun size(): Int { return 2 } } }\n"},
             {"Spec.kt", "class Spec : Base() { fun run(k: Kit): Int { return k.size() } }\n"}},
            "Spec.kt:Spec.run -calls[resolved]-> Base.kt:Base.Kit.size"},
        Use{"Kotlin: an interface's is not inherited",
            {{"Kit.kt", "class Kit { fun size(): Int { return 1 } }\n"},
             {"Port.kt", "interface Port { class Kit { fun size(): Int { return 2 } } }\n"},
             {"Spec.kt", "class Spec : Port { fun run(k: Kit): Int { return k.size() } }\n"}},
            "Spec.kt:Spec.run -calls[resolved]-> Kit.kt:Kit.size"},
        Use{"Kotlin: nor by an interface, nor through a class",
            {{"Kit.kt", "class Kit { fun size(): Int { return 1 } }\n"},
             {"Port.kt", "interface Port { class Kit { fun size(): Int { return 2 } } }\n"
                         "abstract class Low : Port\n"},
             {"Spec.kt", "class Spec : Low() { fun run(k: Kit): Int { return k.size() } }\n"}},
            "Spec.kt:Spec.run -calls[resolved]-> Kit.kt:Kit.size"},
        Use{"C#: a class does not inherit an interface's",
            {{"Kit.cs", "class Kit { public int Size() { return 1; } }\n"},
             {"Port.cs", "interface IPort { class Kit { public int Size() { return 2; } } }\n"},
             {"Spec.cs", "class Spec : IPort { int Run(Kit k) { return k.Size(); } }\n"}},
            "Spec.cs:Spec.Run -calls[resolved]-> Kit.cs:Kit.Size"},
        Use{"Swift: in a package",
            {{"Package.swift",
              "// swift-tools-version:5.9\nimport PackageDescription\n"
              "let package = Package(name: \"P\", targets: [.target(name: \"App\")])\n"},
             {"Sources/App/Kit.swift", "class Kit { func size() -> Int { return 1 } }\n"},
             {"Sources/App/Base.swift",
              "class Base { class Kit { func size() -> Int { return 2 } } }\n"},
             {"Sources/App/Spec.swift",
              "class Spec: Base { func run(k: Kit) -> Int { return k.size() } }\n"}},
            "Sources/App/Spec.swift:Spec.run -calls[resolved]-> "
            "Sources/App/Base.swift:Base.Kit.size"},
        // Files of no package: which `Base` is meant is not proven, nor then whose `Kit`.
        Use{"Swift: of a base that is not proven",
            {{"Kit.swift", "class Kit { func size() -> Int { return 1 } }\n"},
             {"Base.swift", "class Base { class Kit { func size() -> Int { return 2 } } }\n"},
             {"Spec.swift", "class Spec: Base { func run(k: Kit) -> Int { return k.size() } }\n"}},
            "Spec.swift:Spec.run -calls_candidate[heuristic of 2]-> Base.swift:Base.Kit.size"},
        // An extension sees the types of what it extends: `Out.Kit`, not the file's `Kit`.
        Use{"Swift: of the extended type",
            {{"Kit.swift", "class Kit { func size() -> Int { return 1 } }\n"},
             {"Out.swift", "class Out { class Kit { func size() -> Int { return 2 } } }\n"
                           "extension Out { func run(k: Kit) -> Int { return k.size() } }\n"}},
            "Out.swift:Out.run -calls[resolved]-> Out.swift:Out.Kit.size"},
        Use{"Swift: of the extended type, in another file of the module",
            {{"Package.swift",
              "// swift-tools-version:5.9\nimport PackageDescription\n"
              "let package = Package(name: \"P\", targets: [.target(name: \"App\")])\n"},
             {"Sources/App/Kit.swift", "class Kit { func size() -> Int { return 1 } }\n"},
             {"Sources/App/Out.swift",
              "class Out { class Kit { func size() -> Int { return 2 } } }\n"},
             {"Sources/App/More.swift",
              "extension Out {\n  func run(k: Kit) -> Int { return k.size() }\n"
              "  func go(k: Kit) -> Int { return k.size() }\n}\n"}},
            "Sources/App/More.swift:Out.go -calls[resolved]-> Sources/App/Out.swift:Out.Kit.size"},
        // Files of no package: which `Out` is extended is not proven.
        Use{"Swift: of an extended type that is not proven",
            {{"Kit.swift", "class Kit { func size() -> Int { return 1 } }\n"},
             {"Out.swift", "class Out { class Kit { func size() -> Int { return 2 } } }\n"},
             {"More.swift", "extension Out { func run(k: Kit) -> Int { return k.size() } }\n"}},
            "More.swift:Out.run -calls_candidate[heuristic of 2]-> Out.swift:Out.Kit.size"}));

/// `code` in a file beside the package's `Kit` and `Base.Kit`.
std::map<std::string, std::string> two_kits(const std::string& code) {
    return {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
            {"Base.java", kJavaBase},
            {"Spec.java", code}};
}

// A type's name is looked up in the class that writes it, not in the one that uses the value:
// the two may mean another type by it.
INSTANTIATE_TEST_SUITE_P(
    WhereItIsWritten, NestedTypes,
    ::testing::Values(
        Use{"what a method of the class gives another one of the file",
            two_kits("class Spec extends Base { Kit make() { return null; } }\n"
                     "class Helper { int run(Spec s) { return s.make().size(); } }\n"),
            "Spec.java:Helper.run -calls[resolved]-> Base.java:Base.Kit.size"},
        Use{"and the other way round",
            two_kits("class Helper { Kit make() { return null; } }\n"
                     "class Spec extends Base { int run(Helper h) { return h.make().size(); } }\n"),
            "Spec.java:Spec.run -calls[resolved]-> Kit.java:Kit.size"},
        Use{"a field that another file reads",
            {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Base.java", kJavaBase},
             {"Spec.java", "class Spec extends Base { Kit kit; }\n"},
             {"Use.java", "class Use { int run(Spec s) { return s.kit.size(); } }\n"}},
            "Use.java:Use.run -calls[resolved]-> Base.java:Base.Kit.size"},
        Use{"in two classes that mean the same by it",
            two_kits("class Spec extends Base { Kit make() { return null; } }\n"
                     "class Low extends Base { int run(Kit k) { return k.size(); } }\n"),
            "Spec.java:Low.run -calls[resolved]-> Base.java:Base.Kit.size"},
        // Tier 3 has one type for both: whose it is, no name says.
        Use{"in two classes that mean two by it",
            two_kits("class Spec extends Base { Kit make() { return null; } }\n"
                     "class Helper { Kit kit; int run(Spec s) { return s.make().size(); } }\n"),
            "Spec.java:Helper.run -calls[heuristic]-> Kit.java:Kit.size"},
        Use{"an element of a list",
            two_kits("class Spec extends Base { java.util.List<Kit> all; List<Kit> more; }\n"
                     "class Helper { int run(Spec s) { return s.more.get(0).size(); } }\n"),
            "Spec.java:Helper.run -calls[resolved]-> Base.java:Base.Kit.size"},
        Use{"C#: two namespaces of one file",
            {{"A.cs", "namespace A { public class Kit { public int Size() { return 1; } }\n"
                      "  public class Spec { public Kit Make() { return null; } } }\n"},
             {"B.cs", "namespace B { public class Kit { public int Size() { return 2; } } }\n"},
             {"Use.cs", "namespace A { class Low { public Kit Make() { return null; } } }\n"
                        "namespace B { class Use { int Run(A.Low l) { return l.Make().Size(); } "
                        "} }\n"}},
            "Use.cs:B.Use.Run -calls[resolved]-> A.cs:A.Kit.Size"}));

const std::string kOuter = "class Outer {\n  static class Inner { int size() { return 1; }\n"
                           "    static class Deep { int size() { return 2; } } }\n"
                           "  enum Mode { ON; int size() { return 3; } }\n}\n";

/// `code` in a class of another file, beside another class with a `size` and an `Inner`.
std::map<std::string, std::string> outer(const std::string& code) {
    return {{"Outer.java", kOuter},
            {"Other.java",
             "class Other { static class Inner { int size() { return 9; } } int size; }\n"},
            {"Use.java", "class Use {\n" + code + "}\n"}};
}

const std::string kInnerSize = "Use.java:Use.run -calls[resolved]-> Outer.java:Outer.Inner.size";

// A type written by its path: `Outer.Inner`, from a class in view.
INSTANTIATE_TEST_SUITE_P(
    ByItsPath, NestedTypes,
    ::testing::Values(
        Use{"Java: a parameter", outer("  int run(Outer.Inner s) { return s.size(); }\n"),
            kInnerSize},
        Use{"Java: a field", outer("  Outer.Inner s;\n  int run() { return s.size(); }\n"),
            kInnerSize},
        Use{"Java: a new one",
            outer("  int run() { var s = new Outer.Inner(); return s.size(); }\n"), kInnerSize},
        Use{"Java: what a method gives",
            outer("  Outer.Inner make() { return null; }\n  int run() { return make().size(); }\n"),
            kInnerSize},
        Use{"Java: an element of a list",
            outer("  int run(java.util.List<Outer.Inner> all) { return 0; }\n"
                  "  int run(List<Outer.Inner> all) { return all.get(0).size(); }\n"),
            kInnerSize},
        Use{"Java: a cast", outer("  int run(Object o) { return ((Outer.Inner) o).size(); }\n"),
            kInnerSize},
        Use{"Java: two classes deep", outer("  int run(Outer.Inner.Deep s) { return s.size(); }\n"),
            "Use.java:Use.run -calls[resolved]-> Outer.java:Outer.Inner.Deep.size"},
        Use{"Java: an enum", outer("  int run(Outer.Mode m) { return m.size(); }\n"),
            "Use.java:Use.run -calls[resolved]-> Outer.java:Outer.Mode.size"},
        Use{"Java: one of a base of the class it is written behind",
            {{"Base.java", kJavaBase},
             {"Low.java", "class Low extends Base { }\n"},
             {"Kit.java", "class Kit { int size() { return 1; } }\n"},
             {"Use.java", "class Use { int run(Low.Kit k) { return k.size(); } }\n"}},
            "Use.java:Use.run -calls[resolved]-> Base.java:Base.Kit.size"},
        // `Map` is the platform's: no `Map.Entry` of another package is meant.
        Use{"Java: of a class that is not here",
            {{"q/Map.java", "package q;\npublic class Map { public static class Entry {\n"
                            "  public int size() { return 1; } } }\n"},
             {"p/Use.java", "package p;\nimport java.util.Map;\n"
                            "class Use { int run(Map.Entry e) { return e.size(); } }\n"}},
            "p/Use.java:Use.run -calls_candidate[heuristic of 1]-> q/Map.java:Map.Entry.size"},
        Use{"Kotlin: a parameter",
            {{"Outer.kt", "class Outer { class Inner { fun size(): Int { return 1 } } }\n"},
             {"Other.kt", "class Other { fun size(): Int { return 9 } }\n"},
             {"Use.kt", "class Use { fun run(s: Outer.Inner?): Int? { return s?.size() } }\n"}},
            "Use.kt:Use.run -calls[resolved]-> Outer.kt:Outer.Inner.size"},
        Use{"Kotlin: with arguments",
            {{"Outer.kt", "class Outer { class Inner<T> { fun size(): Int { return 1 } } }\n"},
             {"Other.kt", "class Other { fun size(): Int { return 9 } }\n"},
             {"Use.kt", "class Use { fun run(s: Outer.Inner<Int>): Int { return s.size() } }\n"}},
            "Use.kt:Use.run -calls[resolved]-> Outer.kt:Outer.Inner.size"},
        Use{"Swift: a parameter, in a package",
            {{"Package.swift",
              "// swift-tools-version:5.9\nimport PackageDescription\n"
              "let package = Package(name: \"P\", targets: [.target(name: \"App\")])\n"},
             {"Sources/App/Outer.swift",
              "class Outer { class Inner { func size() -> Int { return 1 } } }\n"},
             {"Sources/App/Other.swift", "class Other { func size() -> Int { return 9 } }\n"},
             {"Sources/App/Use.swift",
              "class Use { func run(s: Outer.Inner) -> Int { return s.size() } }\n"}},
            "Sources/App/Use.swift:Use.run -calls[resolved]-> "
            "Sources/App/Outer.swift:Outer.Inner.size"},
        // What `T` is given says which `Inner`, and not the class of that name.
        Use{"Swift: behind a type parameter",
            {{"Outer.swift", "class T { class Inner { func size() -> Int { return 1 } } }\n"
                             "func run<T: Port>(s: T.Inner) -> Int { return s.size() }\n"},
             {"Other.swift", "class Other { func size() -> Int { return 9 } }\n"}},
            "Outer.swift:run -calls_candidate[heuristic of 2]-> Outer.swift:T.Inner.size"}));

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
            "B.cs:B.Run -calls[resolved]-> A.cs:A.Store.Grow"},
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
