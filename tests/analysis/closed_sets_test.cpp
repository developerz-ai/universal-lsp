// Which candidates are a closed set (graph::means_one_of): the lookup proved where they are, and
// could not choose. Every other set is only what has the name, and its reference may mean none.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// The candidate edges out of `from` ("a.py:run") to what is called `to`, by whether they are of
/// a closed set.
struct Sets {
    std::size_t closed = 0;
    std::size_t open = 0;

    friend bool operator==(const Sets&, const Sets&) = default;
};

void PrintTo(const Sets& s, std::ostream* out) {
    *out << s.closed << " closed, " << s.open << " open";
}

Sets sets(const Files& files, const std::string& from, std::string_view to) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto& r = g.resolver();
    const auto cut = from.find(':');
    const auto file = r.find(from.substr(0, cut));
    Sets out;
    if (!file) {
        ADD_FAILURE() << "no file of " << from;
        return out;
    }
    const auto& facts = r.surface(*file);
    for (const auto& e : r.edges(*file)) {
        const auto name = e.from_def == extract::kNone
                              ? std::string_view{}
                              : facts.str(facts.defs.qualified_name[e.from_def]);
        if (!graph::is_candidate(e.kind) || e.to.def == extract::kNone ||
            name != from.substr(cut + 1)) {
            continue;
        }
        const auto& there = r.surface(e.to.file);
        if (there.str(there.defs.name[e.to.def]) == to) {
            ++(graph::means_one_of(e.kind, e.provenance) ? out.closed : out.open);
        }
    }
    return out;
}

TEST(ClosedSets, WhatOnlyHasTheNameIsNone) {
    // `Client` is a gem's: that the workspace opens Banks::Client twice proves nothing of it.
    const Files gem{{"lib/a.rb", "module Banks\n  class Client\n    def go; end\n  end\nend\n"},
                    {"lib/b.rb", "module Banks\n  class Client\n    def stop; end\n  end\nend\n"},
                    {"app/use.rb", "def call_it\n  Client\nend\n"}};
    EXPECT_EQ(sets(gem, "app/use.rb:call_it", "Client"), (Sets{.closed = 0, .open = 2}));
    // Nobody knows what `x` is.
    const Files two{{"a.py", "class Box:\n    def size(self): ...\n\n\n"
                             "class Bag:\n    def size(self): ...\n\n\n"
                             "def run(x):\n    return x.size()\n"}};
    EXPECT_EQ(sets(two, "a.py:run", "size"), (Sets{.closed = 0, .open = 2}));
    const Files overloads{{"A.java", "class Box {\n  int size() { return 1; }\n"
                                     "  int size(int n) { return n; }\n}\n"
                                     "class Use {\n  int run() { return other().size(); }\n}\n"}};
    EXPECT_EQ(sets(overloads, "A.java:Use.run", "size").closed, 0U);
}

// Both namespaces are used, so one of the two is not what compiles there: neither has to be meant.
TEST(ClosedSets, TypesOfTwoNamespacesAreNoPlacesOfOne) {
    const Files files{
        {"a.cs", "namespace A { public class Till {} }\n"},
        {"b.cs", "namespace B { public class Till {} }\n"},
        {"u.cs", "using A;\nusing B;\nclass Use { object Run() { return new Till(); } }\n"}};
    EXPECT_EQ(sets(files, "u.cs:Use.Run", "Till"), (Sets{.closed = 0, .open = 2}));
}

// Of a module the file does not import, `Shape` is most likely another's: one candidate, which
// the reference may not mean.
TEST(ClosedSets, ATypeThatIsDoubtedIsNotTheOnlyOne) {
    const Files swift{
        {"Sources/Geometry/Shape.swift", "public struct Shape { public struct Kind {} }\n"},
        {"Sources/App/main.swift", "func use() { Shape.Kind() }\n"}};
    EXPECT_EQ(sets(swift, "Sources/App/main.swift:use", "Kind"), (Sets{.closed = 0, .open = 1}));
}

TEST(ClosedSets, PlacesOfAContainerNamedInsideItAre) {
    const Files files{{"lib/a.rb", "module Banks\n  class Client\n    def go; end\n  end\nend\n"},
                      {"lib/b.rb", "module Banks\n  class Client\n    def stop; end\n  end\nend\n"},
                      {"lib/c.rb", "module Banks\n  def self.make\n    Client\n  end\nend\n"}};
    EXPECT_EQ(sets(files, "lib/c.rb:Banks::make", "Client"), (Sets{.closed = 2, .open = 0}));
}

TEST(ClosedSets, ClausesOfOneFunctionAre) {
    const Files elixir{
        {"lib/price.ex", "defmodule Price do\n  def label(:free), do: \"free\"\n"
                         "  def label(n), do: n\n  def show(n), do: label(n)\nend\n"},
        {"lib/cart.ex", "defmodule Cart do\n  def line(n), do: Price.label(n)\nend\n"}};
    EXPECT_EQ(sets(elixir, "lib/price.ex:Price.show", "label"), (Sets{.closed = 2, .open = 0}));
    EXPECT_EQ(sets(elixir, "lib/cart.ex:Cart.line", "label"), (Sets{.closed = 2, .open = 0}));
    const Files erlang{{"shop.erl", "-module(shop).\n-export([go/1]).\nlabel(0) -> free;\n"
                                    "label(N) -> N.\ngo(N) -> label(N).\n"}};
    EXPECT_EQ(sets(erlang, "shop.erl:go", "label"), (Sets{.closed = 2, .open = 0}));
    const Files haskell{{"Shop.hs", "module Shop where\n\nlabel :: Int -> String\n"
                                    "label 0 = \"free\"\nlabel n = show n\n\n"
                                    "showAll :: Int -> String\nshowAll n = label n\n"}};
    EXPECT_EQ(sets(haskell, "Shop.hs:showAll", "label"), (Sets{.closed = 2, .open = 0}));
}

TEST(ClosedSets, OverloadsOfAClassWhoseTypeIsKnownAre) {
    const Files cpp{{"main.cpp", "struct Row {\n  int& at(int i);\n  const int& at(int i) const;\n"
                                 "};\nint run(Row& r) { return r.at(1); }\n"}};
    EXPECT_EQ(sets(cpp, "main.cpp:run", "at"), (Sets{.closed = 2, .open = 0}));
    const Files java{{"A.java", "class Box {\n  int size(int n) { return n; }\n"
                                "  int size(String s) { return 1; }\n}\n"
                                "class Use {\n  int run(Box b) { return b.size(1); }\n}\n"}};
    EXPECT_EQ(sets(java, "A.java:Use.run", "size"), (Sets{.closed = 2, .open = 0}));
}

TEST(ClosedSets, OverloadSignaturesOfTypeScriptAre) {
    const Files files{{"a.ts", "export function pick(a: string): string\n"
                               "export function pick(a: number): number\n"
                               "export function pick(a: any): any {\n  return a\n}\n"
                               "export class Bus {\n  on(e: \"a\"): void\n  on(e: \"b\"): void\n"
                               "  on(e: string): void {}\n}\n"},
                      {"b.ts", "import { pick, Bus } from \"./a\"\n"
                               "export function use(b: Bus) { b.on(\"a\"); return pick(1) }\n"}};
    EXPECT_EQ(sets(files, "b.ts:use", "pick"), (Sets{.closed = 3, .open = 0}));
    EXPECT_EQ(sets(files, "b.ts:use", "on"), (Sets{.closed = 3, .open = 0}));
}

// What becomes of the code a macro is given, the macro says; this one nobody here has.
TEST(ClosedSets, WhatAnUnknownMacroIsGivenMayMeanAnother) {
    const Files rust{{"Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n"},
                     {"src/lib.rs", "pub struct Store<T>(T);\nimpl Store<u8> { pub fn make() {} }\n"
                                    "impl Store<u16> { pub fn make() {} }\n"
                                    "fn plain() { Store::make() }\n"
                                    "other! {\n fn given() { Store::make() }\n}\n"}};
    EXPECT_EQ(sets(rust, "src/lib.rs:plain", "make"), (Sets{.closed = 2, .open = 0}));
    EXPECT_EQ(sets(rust, "src/lib.rs:given", "make"), (Sets{.closed = 0, .open = 2}));
}

TEST(ClosedSets, ABaseThatIsNotHereLeavesThemOpen) {
    const Files java{{"A.java", "import org.other.Source;\n\nclass Box extends Source {\n"
                                "  int size(int n) { return n; }\n"
                                "  int size(String s) { return 1; }\n}\n"
                                "class Use {\n  int run(Box b) { return b.size(1); }\n}\n"}};
    EXPECT_EQ(sets(java, "A.java:Use.run", "size"), (Sets{.closed = 0, .open = 2}));
}

// `equals(Object)` is there too, though no source says so.
TEST(ClosedSets, WhatEveryObjectHasMayBeMeantBesideThem) {
    const auto box = [](const std::string& name) {
        return Files{{"A.java", "class Box {\n  boolean " + name + "(Box b) { return true; }\n" +
                                    "  boolean " + name + "(String s) { return true; }\n}\n" +
                                    "class Use {\n  boolean run(Box b, Object o) { return b." +
                                    name + "(o); }\n}\n"}};
    };
    EXPECT_EQ(sets(box("same"), "A.java:Use.run", "same"), (Sets{.closed = 2, .open = 0}));
    EXPECT_EQ(sets(box("equals"), "A.java:Use.run", "equals"), (Sets{.closed = 0, .open = 2}));
}

TEST(ClosedSets, AnotherPartOfAClassMayNameABaseThatIsNotHere) {
    Files files{{"A.cs", "partial class Use {\n  int Size(int n) { return n; }\n"
                         "  int Size(string s) { return 1; }\n"
                         "  int Run(dynamic d) { return Size(d); }\n}\n"}};
    EXPECT_EQ(sets(files, "A.cs:Use.Run", "Size"), (Sets{.closed = 2, .open = 0}));
    files["B.cs"] = "partial class Use : Other.Source {}\n";
    EXPECT_EQ(sets(files, "A.cs:Use.Run", "Size"), (Sets{.closed = 0, .open = 2}));
}

// spring-boot's PropertyMapper.from, beside a test's PropertyMapper in another package.
TEST(ClosedSets, AClassOfAnotherPackageIsNoPartOfOne) {
    const Files java{
        {"core/Mapper.java",
         "package shop.core;\npublic class Mapper {\n"
         "  public void from(String s) {}\n  public void from(Integer n) {}\n}\n"},
        {"other/Mapper.java", "package shop.other;\ninterface Mapper { void map(); }\n"},
        {"web/Use.java", "package shop.web;\nimport shop.core.Mapper;\n"
                         "class Use { void run(String s, Mapper m) { m.from(s); } }\n"}};
    EXPECT_EQ(sets(java, "web/Use.java:Use.run", "from"), (Sets{.closed = 2, .open = 0}));
}

TEST(ClosedSets, AnExtensionMayBeMeantBesideThem) {
    const Files kotlin{{"A.kt", "class Box {\n  fun run(n: Int) {}\n  fun run(s: String) {}\n}\n"
                                "fun use(b: Box) {\n  b.run { }\n}\n"}};
    EXPECT_EQ(sets(kotlin, "A.kt:use", "run").closed, 0U);
}

} // namespace
