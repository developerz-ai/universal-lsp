// A type is what its name means where the file writes it (types/places.hpp), whoever uses the
// value; and a name with dots is a path to one: `Outer.Inner`.
#include "type_uses.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Use;

class TypesWhereWritten : public ::testing::TestWithParam<Use> {};

TEST_P(TypesWhereWritten, HaveTheirMembers) {
    test::expect_edge(GetParam());
}

const std::string kJavaBase = "class Base { static class Kit { int size() { return 2; } } }\n";

/// `code` in a file beside the package's `Kit` and `Base.Kit`.
std::map<std::string, std::string> two_kits(const std::string& code) {
    return {{"Kit.java", "class Kit { int size() { return 1; } }\n"},
            {"Base.java", kJavaBase},
            {"Spec.java", code}};
}

/// `Use.kt` beside the package's `Kit` and `Base.Kit`.
std::map<std::string, std::string> kotlin_kits(const std::string& use) {
    return {{"Base.kt", "class Base { class Kit { fun size(): Int = 2 } }\n"},
            {"Kit.kt", "class Kit { fun size(): Int = 1 }\n"},
            {"Port.kt", "interface Port\n"},
            {"Use.kt", use}};
}

/// More functions that write `Kit` and make an object of a base than places are listed.
std::string many_objects() {
    std::string out = "class Use {\n";
    for (int i = 0; i < 20; ++i) {
        out += "  fun f" + std::to_string(i) +
               "(k: Kit): Int { val p = object : Port {}\n    return k.size() }\n";
    }
    return out + "}\n";
}

/// `first`, then `each` for 20 numbers in the place of its `#`: classes or namespaces that write
/// `Kit`, more than are listed.
std::string and_many(std::string first, const std::string& each) {
    for (int i = 0; i < 20; ++i) {
        for (const char c : each) {
            first += c == '#' ? std::to_string(i) : std::string(1, c);
        }
    }
    return first;
}

/// `Spec` sees `Base.Kit`, and `Helper` the package's.
const std::string kTwoBases = "class Spec extends Base { Kit own;\n"
                              "  int run(Helper h) { return h.make().size(); } }\n"
                              "class Helper extends Port { Kit make() { return null; } }\n";

/// `Spec.java` beside the package's `Kit`, `Base.Kit` and a base that has none.
std::map<std::string, std::string> two_bases(const std::string& code) {
    auto files = two_kits(code);
    files["Port.java"] = "class Port { }\n";
    return files;
}

/// `Use.cs` beside the `Kit` of `A` and that of `B`.
std::map<std::string, std::string> two_namespaces(const std::string& use) {
    return {{"A.cs", "namespace A { public class Port { }\n"
                     "  public class Kit { public int Size() { return 1; } } }\n"},
            {"B.cs", "namespace B { public class Kit { public int Size() { return 2; } } }\n"},
            {"Use.cs", use}};
}

// A type's name is looked up in the class that writes it, not in the one that uses the value:
// the two may mean another type by it.
INSTANTIATE_TEST_SUITE_P(
    WhereItIsWritten, TypesWhereWritten,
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
        Use{"in two that mean two by it, the first of them its base's", two_bases(kTwoBases),
            "Spec.java:Spec.run -calls[heuristic]-> Base.java:Base.Kit.size"},
        Use{"in many, one of them its base's",
            two_bases(and_many(kTwoBases, "class C# extends Port { Kit kit; }\n")),
            "Spec.java:Spec.run -calls[heuristic]-> Base.java:Base.Kit.size"},
        Use{"in many that mean the one there is",
            {{"Base.java", kJavaBase},
             {"Spec.java",
              and_many("class Low extends Base { int run(Kit k) { return k.size(); } }\n",
                       "class C# extends Base { Kit kit; }\n")}},
            "Spec.java:Low.run -calls[resolved]-> Base.java:Base.Kit.size"},
        Use{"an element of a list",
            two_kits("class Spec extends Base { java.util.List<Kit> all; List<Kit> more; }\n"
                     "class Helper { int run(Spec s) { return s.more.get(0).size(); } }\n"),
            "Spec.java:Helper.run -calls[resolved]-> Base.java:Base.Kit.size"},
        Use{"Kotlin: a function that makes an object of a base",
            kotlin_kits("class Use : Port {\n  fun make(): Kit = Kit()\n  fun run(k: Kit): Int {\n"
                        "    val p = object : Port {}\n    return k.size()\n  }\n}\n"),
            "Use.kt:Use.run -calls[resolved]-> Kit.kt:Kit.size"},
        Use{"Kotlin: a function with a class of its own",
            kotlin_kits("class Use : Port {\n  fun make(): Kit = Kit()\n  fun run(k: Kit): Int {\n"
                        "    class Mine\n    return k.size()\n  }\n}\n"),
            "Use.kt:Use.run -calls[resolved]-> Kit.kt:Kit.size"},
        Use{"Kotlin: many functions that make one", kotlin_kits(many_objects()),
            "Use.kt:Use.f7 -calls[resolved]-> Kit.kt:Kit.size"},
        Use{"C#: two namespaces of one file",
            {{"A.cs", "namespace A { public class Kit { public int Size() { return 1; } }\n"
                      "  public class Spec { public Kit Make() { return null; } } }\n"},
             {"B.cs", "namespace B { public class Kit { public int Size() { return 2; } } }\n"},
             {"Use.cs", "namespace A { class Low { public Kit Make() { return null; } } }\n"
                        "namespace B { using A; class Use {\n"
                        "  int Run(Low l) { return l.Make().Size(); } } }\n"}},
            "Use.cs:B.Use.Run -calls[resolved]-> A.cs:A.Kit.Size"},
        // `Make` gives A's `Kit`, not the one visible at the call in B. The bounded
        // scope summary still prevents a certainty claim when too many places use the name.
        Use{"C#: many namespaces of one file",
            two_namespaces(
                and_many("namespace A { class Low { public Kit Make() { return null; } } }\n"
                         "namespace B { using A; class Use { Kit own;\n"
                         "  int Run(Low l) { return l.Make().Size(); } } }\n",
                         "namespace N# { using A; class Use# { Kit kit; } }\n")),
            "Use.cs:B.Use.Run -calls_candidate[heuristic of 1]-> A.cs:A.Kit.Size"},
        Use{"C#: many classes of one namespace",
            two_namespaces(and_many("namespace A {\n  class Use : Port {\n"
                                    "    int Run(Kit k) { return k.Size(); } }\n",
                                    "  class C# : Port { Kit kit; }\n") +
                           "}\n"),
            "Use.cs:A.Use.Run -calls[resolved]-> A.cs:A.Kit.Size"}));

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
    ByItsPath, TypesWhereWritten,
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
            outer("  int run(java.util.List<Outer.Inner> all) { return all.get(0).size(); }\n"),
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
            "Outer.swift:run -calls_candidate[heuristic of 2]-> Outer.swift:T.Inner.size"},
        Use{"Swift: a type parameter with a bound",
            {{"Outer.swift", "class T { func size() -> Int { return 1 } }\n"
                             "func run<T: Port>(s: T) -> Int { return s.size() }\n"},
             {"Other.swift", "class Other { func size() -> Int { return 9 } }\n"}},
            "Outer.swift:run -calls_candidate[heuristic of 2]-> Outer.swift:T.size"},
        Use{"Swift: an enum's, with a bound",
            {{"Outer.swift", "class T { func size() -> Int { return 1 } }\n"
                             "enum Box<T: Port> { case one\n"
                             "  func run(s: T) -> Int { return s.size() } }\n"},
             {"Other.swift", "class Other { func size() -> Int { return 9 } }\n"}},
            "Outer.swift:Box.run -calls_candidate[heuristic of 2]-> Outer.swift:T.size"},
        Use{"Swift: an initializer's",
            {{"Outer.swift", "class T { func size() -> Int { return 1 } }\n"
                             "class Box { init<T>(s: T) { s.size() } }\n"},
             {"Other.swift", "class Other { func size() -> Int { return 9 } }\n"}},
            "Outer.swift:Box.init -calls_candidate[heuristic of 2]-> Outer.swift:T.size"},
        Use{"Java: a constructor's",
            {{"T.java", "class T { int size() { return 1; } }\n"},
             {"Other.java", "class Other { int size() { return 9; } }\n"},
             {"Box.java", "class Box { <T> Box(T s) { s.size(); } }\n"}},
            "Box.java:Box.Box -calls_candidate[heuristic of 2]-> T.java:T.size"},
        // Known to be wrong: `T` is what Box is given. The extension does not say it has one, and
        // Box may be in another file.
        Use{"Swift: pinned, a type's in an extension of it",
            {{"Outer.swift", "class T { func size() -> Int { return 1 } }\n"
                             "struct Box<T> { var held: T }\n"
                             "extension Box { func run(s: T) -> Int { return s.size() } }\n"},
             {"Other.swift", "class Other { func size() -> Int { return 9 } }\n"}},
            "Outer.swift:Box.run -calls[resolved]-> Outer.swift:T.size"},
        Use{"Kotlin: behind a type parameter with a bound",
            {{"Outer.kt", "class T { class Inner { fun size(): Int = 1 } }\n"
                          "fun <T : Port> run(s: T.Inner): Int = s.size()\n"},
             {"Other.kt", "class Other { fun size(): Int = 9 }\n"}},
            "Outer.kt:run -calls_candidate[heuristic of 2]-> Outer.kt:T.Inner.size"}));

// Known to be wrong: in the body of an object of `Base`, `Kit` is `Base.Kit`. The facts do not say
// which names of the function stand in that body, and it is taken for the package's.
TEST(TypesOfAnObjectsBase, PinnedTheyAreNotSeenInItsBody) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, two_kits("class Spec { Object make() { return new Base() {\n"
                           "  int run(Kit k) { return k.size(); } }; } }\n"));
    std::string run;
    for (const auto& e : g.dump_edges()) {
        run += e.starts_with("Spec.java:Spec.make.run ") ? e + "\n" : "";
    }
    EXPECT_NE(run.find(" -references[resolved]-> Kit.java:Kit\n"), std::string::npos) << run;
    EXPECT_EQ(run.find(" -calls[resolved]-> "), std::string::npos)
        << "what is called on it stays a guess\n"
        << run;
}

// `ext.Store`, of a package that is not here, is no class of the file called so.
TEST(TypesOfOtherPackages, AreNotTheClassOfTheirLastName) {
    const std::map<std::string, std::string> kotlin = {
        {"Use.kt", "class Store { fun size(): Int = 1 }\n"
                   "fun near(s: Store): Int = s.size()\nfun far(s: ext.Store): Int = s.size()\n"}};
    const std::map<std::string, std::string> java = {
        {"Use.java", "class Store { int size() { return 1; } }\n"
                     "class Use { int near(Store s) { return s.size(); }\n"
                     "  int far(ext.Store s) { return s.size(); } }\n"}};
    for (const auto& files : {kotlin, java}) {
        graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
        test::load(g, files);
        std::string near;
        for (const auto& e : g.dump_edges()) {
            near += e.find(" -calls[resolved]-> ") != std::string::npos ? e + "\n" : "";
        }
        EXPECT_EQ(near, files.contains("Use.kt")
                            ? "Use.kt:near -calls[resolved]-> Use.kt:Store.size\n"
                            : "Use.java:Use.near -calls[resolved]-> Use.java:Store.size\n");
    }
}

TEST(TypesWhereWrittenCSharp, ScopedParameterAndDictionaryValueKeepTheirExactOwner) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"Plain.cs", "namespace Shop { class Row { public int Size() => 0; } }"},
                   {"Generic.cs", "namespace Shop { class Row<T> { public int Size() => 1; } }"},
                   {"Decoy.cs", "class Row<T> { public int Size() => 2; }"},
                   {"Use.cs", "using System.Collections.Generic;\n"
                              "class Use { int Plain(Shop.Row r) => r.Size();\n"
                              "int Wrapped(Dictionary<Row<int>, Shop.Row<int>> rows, Row<int> key) "
                              "=> rows[key].Size(); }"}});
    std::vector<std::string> calls;
    for (const auto& edge : g.dump_edges()) {
        if (edge.starts_with("Use.cs:Use.Plain -calls") ||
            edge.starts_with("Use.cs:Use.Wrapped -calls")) {
            calls.push_back(edge);
        }
    }
    const std::vector<std::string> expected{
        "Use.cs:Use.Plain -calls[resolved]-> Plain.cs:Shop.Row.Size",
        "Use.cs:Use.Wrapped -calls[resolved]-> Generic.cs:Shop.Row.Size"};
    EXPECT_EQ(calls, expected);
}

} // namespace
