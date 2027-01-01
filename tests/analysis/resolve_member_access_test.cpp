// Member accesses: what the receiver of one is (a type is no value read), and
// whose member a stated receiver (`@qualifier`) names (C#, PHP).
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

void expect_no(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

// A C# name is Unicode: `new Café { Id = 1 }` writes Café's `Id`.
TEST(StatedReceivers, ACSharpTypeNameMayBeNonAscii) {
    const auto found = edges({{"a.cs", "class Café { public int Id { get; set; } }\n"
                                       "class Holder {\n  public int Id { get; set; }\n"
                                       "  void Go() { var c = new Café { Id = 1 }; }\n}\n"}});
    expect(found, "a.cs:Holder.Go -writes[resolved]-> a.cs:Café.Id");
    expect_no(found, "-> a.cs:Holder.Id");
}

// The receiver a `@qualifier` names, as the facts keep it.
std::string receiver_of(const std::string& language, const std::string& source,
                        const std::string& name) {
    const auto facts = test::extract(language, source);
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.str(facts.refs.name[i]) == name) {
            return std::string(facts.str(facts.refs.receiver[i]));
        }
    }
    return "(no reference)";
}

TEST(StatedReceivers, AQualifierKeepsANonAsciiOrNamespacedName) {
    EXPECT_EQ(
        receiver_of("csharp", "class A { void F() { var c = new Café { Id = 1 }; } }\n", "Id"),
        "Café");
    EXPECT_EQ(
        receiver_of("php", "<?php\nfunction f() { return \\Shop\\Store::$count; }\n", "count"),
        "\\Shop\\Store");
    EXPECT_EQ(receiver_of("php", "<?php\nfunction f() { return Café::$count; }\n", "count"),
              "Café");
    EXPECT_EQ(receiver_of("php", "<?php\nfunction f($c) { return $c::$count; }\n", "count"), "?");
}

// `\Shop\Data\Store::$count` is the class `Store` of namespace `Shop\Data`.
TEST(StatedReceivers, APhpStaticPropertyKeepsItsQualifiedOrUnicodeClass) {
    const auto found =
        edges({{"a.php", "<?php\nnamespace Shop\\Data;\nclass Store { public static $count = 0; }\n"
                         "namespace Shop;\nclass Café { public static $count = 0; }\n"
                         "namespace App;\nclass Client {\n  public static $count = 0;\n"
                         "  function go() {\n    \\Shop\\Data\\Store::$count = 1;\n"
                         "    return \\Shop\\Café::$count;\n  }\n}\n"}});
    expect(found, "a.php:App\\Client::go -writes[resolved]-> a.php:Shop\\Data\\Store::count");
    expect(found, "a.php:App\\Client::go -reads[resolved]-> a.php:Shop\\Café::count");
    expect_no(found, "-> a.php:App\\Client::count");
}

// PHP arrays are values: writing an element writes the property; so do `+=` and `++`.
TEST(StatedReceivers, APhpPropertyIsWrittenThroughAStaticOrAnArrayOffset) {
    const auto found =
        edges({{"a.php", "<?php\nclass Counter {\n"
                         "  private static $count = 0;\n  private static $seen = [];\n"
                         "  private $lines = [];\n  private $total = 0;\n"
                         "  function add($l) {\n    self::$count = 1;\n"
                         "    self::$seen[$l] = true;\n    $this->lines[] = $l;\n"
                         "    $this->total += 1;\n  }\n"
                         "  function bump() { self::$count++; }\n}\n"}});
    for (const std::string member : {"count", "seen", "lines", "total"}) {
        expect(found, "a.php:Counter::add -writes[resolved]-> a.php:Counter::" + member);
    }
    expect(found, "a.php:Counter::bump -writes[resolved]-> a.php:Counter::count");
}

// `Customer = { Name = "b" }` sets Customer's `Name`, never `Customer` itself;
// `Lines = { 1 }` adds to the list it reads.
TEST(StatedReceivers, ACSharpNestedInitializerReadsItsMember) {
    const auto found =
        edges({{"a.cs", "using System.Collections.Generic;\n"
                        "class Customer { public string Name { get; set; } }\n"
                        "class Order {\n  public Customer Customer { get; } = new Customer();\n"
                        "  public List<int> Lines { get; } = new List<int>();\n}\n"
                        "class Holder {\n  void Go() {\n"
                        "    var o = new Order { Customer = { Name = \"b\" }, Lines = { 1 } };\n"
                        "  }\n}\n"}});
    expect(found, "a.cs:Holder.Go -reads[resolved]-> a.cs:Order.Customer");
    expect(found, "a.cs:Holder.Go -reads[resolved]-> a.cs:Order.Lines");
    expect_no(found, "writes[resolved]-> a.cs:Order.");
}

// `Helper.Assist()`, `Item.Limit`: the qualifier names a type, which is
// referenced, not read as a value. A variable of that spelling is read.
TEST(TypeQualifiers, ACSharpTypeQualifierIsAReferenceNotARead) {
    const auto found =
        edges({{"generic.cs", "static class Helper<T> { public static void Assist() {} }\n"},
               {"a.cs", "static class Helper { public static void Assist() {} }\n"
                        "class Item { public static int Limit = 1; }\n"
                        "class P {\n  void M() { Helper.Assist(); var l = Item.Limit; }\n"
                        "  void N(Item Helper) { var x = Helper.ToString(); }\n}\n"}});
    expect(found, "a.cs:P.M -references[resolved]-> a.cs:Helper");
    expect(found, "a.cs:P.M -references[resolved]-> a.cs:Item");
    expect(found, "a.cs:P.M -calls[resolved]-> a.cs:Helper.Assist");
    expect(found, "a.cs:P.M -reads[resolved]-> a.cs:Item.Limit");
    expect_no(found, "-> generic.cs:Helper");
    expect_no(found, "a.cs:P.N -references[resolved]-> a.cs:Helper\n");
    expect_no(found, "-reads[resolved]-> a.cs:Helper\n");
    expect_no(found, "-reads[resolved]-> a.cs:Item\n");
}

// `this.size` is a field, whatever method is called so: the class's own hid the field of its base,
// and one beside the field made both a guess. `this::size` is the method.
TEST(MemberReads, MeanNoMethodWhereACallIsWrittenAsOne) {
    const auto java =
        edges({{"a/Base.java", "package a;\nclass Base { int size; }\n"},
               {"a/Till.java", "package a;\nclass Till extends Base {\n"
                               "  int size() { return size; }\n  int own() { return this.size; }\n"
                               "  Runnable ref() { return this::size; }\n"
                               "  static int of(Till t) { return t.size; }\n}\n"},
               {"a/Both.java", "package a;\nclass Both {\n  int count;\n"
                               "  int count() { return this.count; }\n}\n"},
               {"a/None.java", "package a;\nclass None extends lib.Far {\n"
                               "  int depth() { return depth; }\n}\n"}});
    for (const std::string from : {"size", "own", "of"}) {
        expect(java, "a/Till.java:Till." + from + " -reads[resolved]-> a/Base.java:Base.size");
    }
    expect(java, "a/Till.java:Till.ref -reads[resolved]-> a/Till.java:Till.size");
    expect(java, "a/Both.java:Both.count -reads[resolved]-> a/Both.java:Both.count");
    expect_no(java, "-> a/None.java:None.depth");

    const auto kotlin = edges({{"a.kt", "package a\n\nopen class Base { val size = 1 }\n"
                                        "class Till : Base() {\n    fun size(): Int = size\n"
                                        "    fun own() = this.size\n    fun ref() = this::size\n"
                                        "    fun call() = this.size()\n}\n"
                                        "class Held {\n    val run: () -> Int = { 1 }\n"
                                        "    fun call() = this.run()\n}\n"}});
    for (const std::string from : {"size", "own"}) {
        expect(kotlin, "a.kt:Till." + from + " -reads[resolved]-> a.kt:Base.size");
    }
    expect(kotlin, "a.kt:Till.ref -reads[resolved]-> a.kt:Till.size");
    expect(kotlin, "a.kt:Till.call -calls[resolved]-> a.kt:Till.size");
    expect(kotlin, "a.kt:Held.call -calls[resolved]-> a.kt:Held.run");

    // Laravel's `$this->ropes` runs `ropes()`, where nothing declares such a property.
    const auto php = edges({{"a.php", "<?php\nuse Illuminate\\Database\\Eloquent\\Model;\n"
                                      "class Base extends Model { protected $size = 1; }\n"
                                      "class Till extends Base {\n"
                                      "  function size() { return $this->size; }\n"
                                      "  function ropes() { return 1; }\n"
                                      "  function all() { return $this->ropes; }\n}\n"}});
    expect(php, "a.php:Till::size -reads[resolved]-> a.php:Base::size");
    expect(php, "a.php:Till::all -reads[resolved]-> a.php:Till::ropes");
}

// `app.Run()` of a value nobody tells the type of may be of any class of the workspace, but not
// what a class in another file keeps to itself.
TEST(PrivateMembers, OfAnotherFileAreNoCandidates) {
    const auto shown = edges({{"p.cs", "public class P { public void Run() { } }\n"},
                              {"q.cs", "public class Q { private void Run() { } }\n"},
                              {"r.cs", "public class R { void Run() { } }\n"},
                              {"i.cs", "public interface I { void Run(); }\n"},
                              {"use.cs", "class U { void Go() { Pick().Run(); } }\n"}});
    expect(shown, "use.cs:U.Go -calls_candidate[heuristic of 2]-> i.cs:I.Run");
    expect(shown, "use.cs:U.Go -calls_candidate[heuristic of 2]-> p.cs:P.Run");
    expect_no(shown, "-> q.cs:Q.Run");
    expect_no(shown, "-> r.cs:R.Run");
    expect_no(edges({{"Q.java", "class Q { private void run() {} }\n"},
                     {"U.java", "class U { void go() { pick().run(); } }\n"}}),
              "-> Q.java:Q.run");
    expect_no(edges({{"q.kt", "class Q { private fun run() {} }\n"},
                     {"u.kt", "class U { fun go() { pick().run() } }\n"}}),
              "-> q.kt:Q.run");
    // TypeScript's `any` has it all.
    expect(edges({{"q.ts", "export class Q { private run() {} }\n"},
                  {"u.ts", "function go(x: any) { x.run(); }\n"}}),
           "u.ts:go -calls_candidate[heuristic of 1]-> q.ts:Q.run");
    // Another part of the class is in reach.
    expect(edges({{"a.cs", "partial class Q { private void Run() { } }\n"},
                  {"b.cs", "partial class Q { void Go() { Pick().Run(); } }\n"}}),
           "b.cs:Q.Go -calls_candidate[heuristic of 1]-> a.cs:Q.Run");
}

// A line in the wrong place, as a file has it while it is written: `load` is of the namespace, and
// of no class that is called as the function around that.
TEST(TypeQualifiers, APhpFunctionAroundANamespaceIsNoClass) {
    const auto found = edges({{"a.php", "<?php\nfunction Till() {\nnamespace Shop;\n"
                                        "function load() { $this->sell(); }\n}\n"},
                              {"b.php", "<?php\nclass Till { function sell() {} }\n"}});
    expect(found, "a.php:Till::Shop\\load -calls_candidate[heuristic of 1]-> b.php:Till::sell");
}

} // namespace
