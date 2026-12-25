// Java and Kotlin in one package: each sees the class files the other becomes. Every case is
// asked for all the edges of one file, so that one too many fails it as one too few does.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

struct Shared {
    std::string what;
    Files files;
    std::string from;               // the file whose edges are asked
    std::vector<std::string> edges; // all of them but `contains` and `imports`, without `from`
};

void PrintTo(const Shared& s, std::ostream* out) {
    *out << s.what;
}

std::vector<std::string> edges_of(const graph::CodeGraph& g, const std::string& file) {
    std::vector<std::string> out;
    for (const auto& e : g.dump_edges()) {
        if ((e.starts_with(file + ":") || e.starts_with(file + " ")) &&
            e.find(" -contains[") == std::string::npos &&
            e.find(" -imports[") == std::string::npos) {
            out.push_back(e.substr(file.size() + 1));
        }
    }
    std::ranges::sort(out);
    return out;
}

class SharedPackages : public ::testing::TestWithParam<Shared> {};

TEST_P(SharedPackages, SeeEachOther) {
    auto wanted = GetParam().edges;
    std::ranges::sort(wanted);
    // In either order: the first file of the second language is news to all of the first.
    for (const bool backwards : {false, true}) {
        SCOPED_TRACE(backwards ? "last file first, and one by one" : "all at once");
        graph::CodeGraph g{parse::LanguageRegistry::builtin(), test::kFixtureRoot};
        if (backwards) {
            for (auto it = GetParam().files.rbegin(); it != GetParam().files.rend(); ++it) {
                test::load(g, {*it});
            }
        } else {
            test::load(g, GetParam().files);
        }
        EXPECT_EQ(edges_of(g, GetParam().from), wanted);
    }
}

/// `code` in `p/U.kt`, beside `java` in `p/Jay.java`.
Shared kotlin(std::string what, const std::string& java, const std::string& code,
              std::vector<std::string> edges) {
    return {std::move(what),
            {{"p/Jay.java", "package p;\n" + java}, {"p/U.kt", "package p\n" + code}},
            "p/U.kt",
            std::move(edges)};
}

const std::string kJay =
    "public class Jay {\n  public static final int LIMIT = 8;\n  public int count;\n"
    "  private String name;\n  private boolean open;\n"
    "  public static Jay make() { return new Jay(); }\n"
    "  public String getName() { return name; }\n  public void setName(String n) { }\n"
    "  public boolean isOpen() { return open; }\n  public void setOpen(boolean o) { }\n"
    "  public String getURL() { return name; }\n  public int run(int n) { return n; }\n"
    "  public String getName(int n) { return name; }\n  static int getStill() { return 1; }\n"
    "  public static class Kit { public int go() { return 1; } }\n}\n";

INSTANTIATE_TEST_SUITE_P(
    FromKotlin, SharedPackages,
    ::testing::Values(
        kotlin("a base, and what it hands down", kJay,
               "class K : Jay() { fun f(): Int { return run(1) } }\n",
               {"K -extends[resolved]-> p/Jay.java:Jay",
                "K.f -calls[resolved]-> p/Jay.java:Jay.run"}),
        kotlin(
            "a type, a call that makes one, a static, a constant", kJay,
            "fun f(j: Jay): Int { return j.run(Jay.LIMIT) }\nfun g() { Jay.make().run(1) }\n"
            "fun h() { val j = Jay()\n j.run(2) }\n",
            {"f -references[resolved]-> p/Jay.java:Jay", "f -calls[resolved]-> p/Jay.java:Jay.run",
             "f -reads[resolved]-> p/Jay.java:Jay.LIMIT",
             "g -references[resolved]-> p/Jay.java:Jay", "g -calls[resolved]-> p/Jay.java:Jay.make",
             "g -calls[resolved]-> p/Jay.java:Jay.run", "h -calls[resolved]-> p/Jay.java:Jay",
             "h -calls[resolved]-> p/Jay.java:Jay.run"}),
        kotlin("getters and setters as properties", kJay,
               "fun f(j: Jay): String { return j.name + j.url }\nfun g(j: Jay) { j.name = \"x\" }\n"
               "fun h(j: Jay) { j.isOpen = j.isOpen }\nfun i(j: Jay): Int { return j.count }\n",
               {"f -references[resolved]-> p/Jay.java:Jay",
                "f -calls[resolved]-> p/Jay.java:Jay.getName",
                "f -calls[resolved]-> p/Jay.java:Jay.getURL",
                "g -references[resolved]-> p/Jay.java:Jay",
                "g -calls[heuristic]-> p/Jay.java:Jay.setName",
                "h -references[resolved]-> p/Jay.java:Jay",
                "h -calls[resolved]-> p/Jay.java:Jay.isOpen",
                "h -calls[heuristic]-> p/Jay.java:Jay.setOpen",
                "i -references[resolved]-> p/Jay.java:Jay",
                "i -reads[resolved]-> p/Jay.java:Jay.count"}),
        kotlin("what a getter gives",
               "public class Jay { public Kit getKit() { return null; } }\n"
               "class Kit { int go() { return 1; } }\n",
               "fun f(j: Jay): Int { return j.kit.go() }\n",
               {"f -references[resolved]-> p/Jay.java:Jay",
                "f -calls[resolved]-> p/Jay.java:Jay.getKit",
                "f -calls[resolved]-> p/Jay.java:Kit.go"}),
        kotlin("a getter in the class that is built on it", kJay,
               "class K : Jay() { fun f(): String { return name + this.name } }\n",
               {"K -extends[resolved]-> p/Jay.java:Jay",
                "K.f -calls[resolved]-> p/Jay.java:Jay.getName"}),
        kotlin(
            "the setter that takes what the getter gives",
            "public class Jay {\n  public Kit getKit() { return null; }\n"
            "  public void setKit(Kit k) { }\n  public void setKit(int n) { }\n}\nclass Kit { }\n",
            "fun f(j: Jay, k: Kit) { j.kit = k }\n",
            {"f -references[resolved]-> p/Jay.java:Jay", "f -references[resolved]-> p/Jay.java:Kit",
             "f -calls[heuristic]-> p/Jay.java:Jay.setKit"}),
        kotlin("a field two may see, and its getter",
               "public class Jay { protected int size; public int getSize() { return size; } }\n",
               "fun f(j: Jay): Int { return j.size }\n",
               {"f -references[resolved]-> p/Jay.java:Jay",
                "f -reads[resolved]-> p/Jay.java:Jay.size"}),
        kotlin("a value whose type is not told", kJay,
               "fun f() { val j = far()\n j.name\n j.name = 1 }\n",
               {"f -calls_candidate[heuristic of 1]-> p/Jay.java:Jay.getName",
                "f -calls_candidate[heuristic of 1]-> p/Jay.java:Jay.setName"}),
        kotlin("an extension of a class of Java", kJay,
               "fun Jay.twice(): Int { return run(2) }\nfun f(j: Jay): Int { return j.twice() }\n",
               {"Jay.twice -references[resolved]-> p/Jay.java:Jay",
                "Jay.twice -calls[resolved]-> p/Jay.java:Jay.run",
                "f -references[resolved]-> p/Jay.java:Jay",
                "f -calls[resolved]-> p/U.kt:Jay.twice"}),
        kotlin(
            "an enum, a nested class, an annotation",
            "public enum Jay { RED, BLUE; public static class Kit { public int go() { return 1; } "
            "} }\n@interface Mark { }\n",
            "@Mark fun f(k: Jay.Kit): Int { return k.go() }\n"
            "fun g(j: Jay): Int { return when (j) { Jay.RED -> 1\n else -> 2 } }\n",
            {"f -decorates[resolved]-> p/Jay.java:Mark", "f -references[resolved]-> p/Jay.java:Jay",
             "f -references[resolved]-> p/Jay.java:Jay.Kit",
             "f -calls[heuristic]-> p/Jay.java:Jay.Kit.go",
             "g -references[resolved]-> p/Jay.java:Jay",
             "g -reads[resolved]-> p/Jay.java:Jay.RED"}),
        kotlin("an interface it implements",
               "public interface Jay {\n  void run(int n);\n  void run(String s);\n"
               "  String name(java.util.List<String> l, long[] a, Object o);\n  String "
               "getTitle();\n}\n",
               "class K : Jay {\n  override fun run(n: Int) {}\n  override fun run(s: String?) {}\n"
               "  override fun name(l: MutableList<String>, a: LongArray, o: Any): String { return "
               "\"\" }\n  override fun getTitle(): String { return \"\" }\n  fun other() {}\n}\n",
               {"K -extends[resolved]-> p/Jay.java:Jay",
                "K.run -overrides[resolved]-> p/Jay.java:Jay.run",
                "K.run -overrides[resolved]-> p/Jay.java:Jay.run",
                "K.name -overrides[resolved]-> p/Jay.java:Jay.name",
                "K.getTitle -overrides[resolved]-> p/Jay.java:Jay.getTitle"}),
        // No getter: it takes something, or needs no object.
        kotlin("methods that only look like getters", kJay,
               "fun f(j: Jay) { j.still }\n"
               "fun g() { val j = far()\n j.still }\n",
               {"f -references[resolved]-> p/Jay.java:Jay"}),
        Shared{"a protected field of another package, and its getter",
               {{"q/Jay.java", "package q;\npublic class Jay { protected int size; int kept;\n"
                               "  public int getSize() { return size; }\n"
                               "  public int getKept() { return kept; } }\n"},
                {"p/U.kt", "package p\nimport q.Jay\nfun f(j: Jay): Int { return j.kept }\n"
                           "fun g(j: Jay): Int { return j.size }\n"}},
               "p/U.kt",
               {"f -references[resolved]-> q/Jay.java:Jay",
                "f -calls[resolved]-> q/Jay.java:Jay.getKept",
                "g -references[resolved]-> q/Jay.java:Jay",
                "g -reads_candidate[heuristic of 2]-> q/Jay.java:Jay.size",
                "g -calls_candidate[heuristic of 2]-> q/Jay.java:Jay.getSize"}},
        // `Kit` of another package is none of this one's: nothing says that it is meant.
        Shared{
            "a static of a class of another package",
            {{"q/Kit.java", "package q;\npublic class Kit { public static int go() { return 1; } "
                            "}\n"},
             {"p/U.kt", "package p\nfun f(): Int { return Kit.go() }\n"}},
            "p/U.kt",
            {"f -calls_candidate[heuristic of 1]-> q/Kit.java:Kit.go"}},
        // `pick(String)` is another method than `pick(int)`, and `fill` one whatever `T` is.
        kotlin("methods of the same names and other parameters",
               "public class Jay<T> {\n  public void pick(int n) { }\n"
               "  public void fill(T t) { }\n  void hide() { }\n  private void own() { }\n}\n",
               "class K : Jay<Int>() {\n  fun pick(n: String) {}\n"
               "  override fun fill(t: Int) {}\n  fun own() {}\n}\n",
               {"K -extends[resolved]-> p/Jay.java:Jay",
                "K.fill -overrides[resolved]-> p/Jay.java:Jay.fill"}),
        // Another package of Java's is not seen, whatever is called so there.
        Shared{"a class of another package",
               {{"q/Jay.java", "package q;\n" + kJay}, {"p/U.kt", "package p\nclass K : Jay()\n"}},
               "p/U.kt",
               {}},
        Shared{
            "a class in a class of another package",
            {{"q/Kit.kt", "package q\nclass Kit { object Part { fun go(): Int { return 1 } } }\n"},
             {"q/Jay.java", "package q;\npublic class Jay { public static class Part {\n"
                            "  public static final int SIZE = 1; } }\n"},
             {"p/U.kt", "package p\nimport q.Kit\nimport q.Jay\n"
                        "fun f(): Int { return Kit.Part.go() }\n"
                        "fun g(): Int { return Jay.Part.SIZE }\n"}},
            "p/U.kt",
            {"f -references[resolved]-> q/Kit.kt:Kit",
             "f -references[resolved]-> q/Kit.kt:Kit.Part",
             "f -calls[resolved]-> q/Kit.kt:Kit.Part.go",
             "g -references[resolved]-> q/Jay.java:Jay",
             "g -references[resolved]-> q/Jay.java:Jay.Part",
             "g -reads[resolved]-> q/Jay.java:Jay.Part.SIZE"}},
        // A page shows the same program in each language, and neither uses the other's.
        Shared{"a page with the code of both",
               {{"p/doc.md", "# Doc\n\n```java\nclass Gist { }\nclass A { Gist g; }\n```\n\n"
                             "```kotlin\nclass Gist\nclass B { fun f(g: Gist) {} }\n```\n"},
                {"p/Jay.java", "package p;\nclass Jay { }\n"},
                {"p/Kay.kt", "package p\nclass Kay\n"}},
               "p/doc.md",
               {"A.g -references[resolved]-> p/doc.md:Gist",
                "B.f -references[resolved]-> p/doc.md:Gist"}},
        Shared{
            "imports, by name and on demand",
            {{"q/Jay.java", "package q;\n" + kJay},
             {"q/Kay.java", "package q;\npublic class Kay { public static int of() { return 1; } "
                            "}\n"},
             {"p/U.kt", "package p\nimport q.*\nimport q.Jay as J\nimport q.Jay.make\n"
                        "class K : J() { fun f(): String { return name } }\n"
                        "fun g(): Int { return Kay.of() }\nfun h() { make().run(1) }\n"}},
            "p/U.kt",
            {"K -extends[resolved]-> q/Jay.java:Jay",
             "K.f -calls[resolved]-> q/Jay.java:Jay.getName",
             "g -references[resolved]-> q/Kay.java:Kay", "g -calls[resolved]-> q/Kay.java:Kay.of",
             "h -calls[resolved]-> q/Jay.java:Jay.make",
             "h -calls[resolved]-> q/Jay.java:Jay.run"}}));

/// `code` in `p/U.java`, beside `kotlin` in `p/util.kt`.
Shared java(std::string what, const std::string& kotlin, const std::string& code,
            std::vector<std::string> edges) {
    return {std::move(what),
            {{"p/util.kt", "package p\n" + kotlin}, {"p/U.java", "package p;\n" + code}},
            "p/U.java",
            std::move(edges)};
}

const std::string kKay =
    "open class Kay(val size: Int, var name: String) {\n  var isOpen = false\n"
    "  val kit: Kit = Kit()\n  @JvmField val raw = 1\n  private val own = 2\n"
    "  open fun run(n: Int): Int { return n }\n"
    "  companion object {\n    const val LIMIT = 8\n    @JvmStatic fun make(): Kay { return Kay(1, "
    "\"\") }\n    fun build(): Kay { return Kay(2, \"\") }\n  }\n}\n"
    "class Kit { fun go(): Int { return 1 } }\n"
    "object One { fun go(): Int { return 1 }\n  @JvmStatic fun fast(): Int { return 2 } }\n"
    "fun top(): Kay { return Kay(3, \"\") }\nval level: Int = 1\n"
    "fun Kay.twice(): Int { return 2 }\ntypealias Alias = Kay\n";

INSTANTIATE_TEST_SUITE_P(
    FromJava, SharedPackages,
    ::testing::Values(
        java("a base, and what it hands down", kKay,
             "class U extends Kay { U() { super(1, \"\"); } int f() { return run(1); } }\n",
             {"U -extends[resolved]-> p/util.kt:Kay", "U.U -calls[resolved]-> p/util.kt:Kay",
              "U.f -calls[resolved]-> p/util.kt:Kay.run"}),
        java("properties as getters and setters", kKay,
             "class U {\n  int f(Kay k) { return k.getSize(); }\n"
             "  void g(Kay k) { k.setName(k.getName()); }\n"
             "  void h(Kay k) { k.setOpen(k.isOpen()); }\n  int i(Kay k) { return k.raw; }\n"
             "  int j(Kay k) { return k.getKit().go(); }\n}\n",
             {"U.f -references[resolved]-> p/util.kt:Kay",
              "U.f -reads[resolved]-> p/util.kt:Kay.size",
              "U.g -references[resolved]-> p/util.kt:Kay",
              "U.g -reads[resolved]-> p/util.kt:Kay.name",
              "U.g -writes[resolved]-> p/util.kt:Kay.name",
              "U.h -references[resolved]-> p/util.kt:Kay",
              "U.h -reads[resolved]-> p/util.kt:Kay.isOpen",
              "U.h -writes[resolved]-> p/util.kt:Kay.isOpen",
              "U.i -references[resolved]-> p/util.kt:Kay",
              "U.i -reads[resolved]-> p/util.kt:Kay.raw",
              "U.j -references[resolved]-> p/util.kt:Kay",
              "U.j -reads[resolved]-> p/util.kt:Kay.kit",
              "U.j -calls[resolved]-> p/util.kt:Kit.go"}),
        java("what a companion and an object have", kKay,
             "class U {\n  int a() { return Kay.LIMIT; }\n  int b() { return Kay.make().run(1); }\n"
             "  int c() { return Kay.Companion.build().run(2); }\n"
             "  int d() { return One.INSTANCE.go(); }\n  int e() { return One.fast(); }\n}\n",
             {"U.a -references[resolved]-> p/util.kt:Kay",
              "U.a -reads[resolved]-> p/util.kt:Kay.LIMIT",
              "U.b -references[resolved]-> p/util.kt:Kay",
              "U.b -calls[resolved]-> p/util.kt:Kay.make",
              "U.b -calls[resolved]-> p/util.kt:Kay.run",
              "U.c -references[resolved]-> p/util.kt:Kay",
              "U.c -calls[resolved]-> p/util.kt:Kay.build",
              "U.c -calls[resolved]-> p/util.kt:Kay.run",
              "U.d -references[resolved]-> p/util.kt:One",
              "U.d -calls[resolved]-> p/util.kt:One.go",
              "U.e -references[resolved]-> p/util.kt:One",
              "U.e -calls[resolved]-> p/util.kt:One.fast"}),
        java("a file's functions, and its values", kKay,
             "class U {\n  int f() { return UtilKt.top().run(1); }\n"
             "  int g() { return UtilKt.getLevel(); }\n  int h(Kay k) { return UtilKt.twice(k); "
             "}\n}\n",
             {"U.f -calls[resolved]-> p/util.kt:top", "U.f -calls[resolved]-> p/util.kt:Kay.run",
              "U.g -reads[resolved]-> p/util.kt:level", "U.h -references[resolved]-> p/util.kt:Kay",
              "U.h -calls[resolved]-> p/util.kt:Kay.twice"}),
        // Java sees none of these by its name: a function outside a class, an extension as a
        // method, an alias, a private property.
        java("what is not in a class file so", kKay,
             "class U {\n  void f() { top(); }\n  void g(Kay k) { k.twice(); }\n  Alias h;\n"
             "  void i(Kay k) { k.getOwn(); }\n  int j() { return level; }\n}\n",
             {"U.g -references[resolved]-> p/util.kt:Kay",
              "U.i -references[resolved]-> p/util.kt:Kay"}),
        java("a name the file gives its class", "",
             "class U { int f() { return Tools.top() + UtilKt.top(); } }\n", {}),
        // Declared in a class, an extension is a method of that class, and takes the value first.
        java("an extension of a class's own",
             "class Kay { fun Kit.twice(): Int { return 2 } }\nclass Kit\n",
             "class U { int f(Kay k, Kit t) { return k.twice(t); }\n"
             "  int g(Kit t) { return any().twice(t); } }\n",
             {"U.f -references[resolved]-> p/util.kt:Kay",
              "U.f -references[resolved]-> p/util.kt:Kit",
              "U.f -calls[resolved]-> p/util.kt:Kay.twice",
              "U.g -references[resolved]-> p/util.kt:Kit",
              "U.g -calls_candidate[heuristic of 1]-> p/util.kt:Kay.twice"}),
        // PINNED (known-limits.md): a name an annotation gives one function, and a companion's own.
        java("a function and a companion with a name of their own",
             "@JvmName(\"other\") fun top() {}\nclass Kay { companion object Factory { fun make() "
             "{} "
             "} }\n",
             "class U { void f() { UtilKt.other(); }\n  void g() { Kay.Factory.make(); } }\n",
             {"U.g -references[resolved]-> p/util.kt:Kay"}),
        // `top` is a method of the class around, or of a base that is not here.
        Shared{"files beside each other that say no package",
               {{"U.java", "class U extends org.far.Base {\n  void f() { top(); }\n"
                           "  void g() { UtilKt.top(); }\n  void h() { new Kay(); }\n}\n"},
                {"util.kt", "fun top() {}\nclass Kay\n"}},
               "U.java",
               {"U.g -calls[resolved]-> util.kt:top", "U.h -instantiates[resolved]-> util.kt:Kay"}},
        Shared{"a private function of the file beside it, which says no package",
               {{"U.kt", "fun f() { own() }\nfun g() { top() }\n"},
                {"util.kt", "private fun own() {}\nfun top() {}\n"}},
               "U.kt",
               {"g -calls[resolved]-> util.kt:top"}},
        java("a value whose type is not told", kKay,
             "class U { void f() { any().getSize(); any().setName(\"\"); }\n"
             "  void g() { any().getOwn(); any().twice(); any().top(); } }\n",
             {"U.f -reads_candidate[heuristic of 1]-> p/util.kt:Kay.size",
              "U.f -writes_candidate[heuristic of 1]-> p/util.kt:Kay.name"}),
        java(
            "what overrides",
            "interface Kay {\n  val name: String\n  var size: Int\n  fun run(n: Int, s: "
            "List<String>)\n"
            "  fun run(n: Long, s: List<String>)\n  fun fill(a: Array<String>)\n}\n",
            "class U implements Kay {\n  @Override public String getName() { return \"\"; }\n"
            "  @Override public int getSize() { return 1; }\n"
            "  @Override public void setSize(int n) { }\n"
            "  @Override public void run(int n, java.util.List<String> s) { }\n"
            "  @Override public void run(long n, java.util.List<String> s) { }\n"
            "  @Override public void fill(String[] a) { }\n  public int getSize(int n) { return n; "
            "}\n}\n",
            {"U -extends[resolved]-> p/util.kt:Kay",
             "U.getName -overrides[resolved]-> p/util.kt:Kay.name",
             "U.getSize -overrides[resolved]-> p/util.kt:Kay.size",
             "U.setSize -overrides[resolved]-> p/util.kt:Kay.size",
             "U.run -overrides[resolved]-> p/util.kt:Kay.run",
             "U.run -overrides[resolved]-> p/util.kt:Kay.run",
             "U.fill -overrides[resolved]-> p/util.kt:Kay.fill"}),
        java(
            "methods of the same names and other parameters",
            "open class Kay {\n  open fun pick(n: Int) {}\n  open val size: Int = 1\n"
            "  private val own = 1\n}\n",
            "class U extends Kay {\n  void pick(String s) { }\n  int getSize(int n) { return n; }\n"
            "  int getOwn() { return 1; }\n}\n",
            {"U -extends[resolved]-> p/util.kt:Kay"}),
        Shared{"a file's class by its import, and its functions",
               {{"q/util.kt", "@file:JvmName(\"Tools\")\npackage q\n" + kKay},
                {"q/other.kt", "package q\nfun top() {}\nfun far() {}\n"},
                {"p/U.java",
                 "package p;\nimport q.Tools;\nimport static q.OtherKt.far;\n"
                 "import static q.Tools.*;\nimport static q.Kay.make;\n"
                 "class U {\n  void a() { Tools.top(); }\n  void b() { far(); }\n"
                 "  void c() { top(); }\n  void d() { make(); }\n  void e() { q.OtherKt.top(); }\n"
                 "  void f() { q.UtilKt.top(); }\n}\n"}},
               "p/U.java",
               {"U.a -calls[resolved]-> q/util.kt:top", "U.b -calls[resolved]-> q/other.kt:far",
                "U.c -calls[resolved]-> q/util.kt:top", "U.d -calls[resolved]-> q/util.kt:Kay.make",
                "U.e -calls[resolved]-> q/other.kt:top"}}));

// `INSTANCE` is an object's by Kotlin's own rule. A property called so holds what it says.
TEST(FieldsOfAnObject, APropertyOfTheNameIsNoObjectOfItsClass) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin(), test::kFixtureRoot};
    test::load(g, {{"p/util.kt", "package p\nclass Registry { fun close() {} }\nclass Store {\n"
                                 "  fun close() {}\n  companion object {\n"
                                 "    @JvmField val INSTANCE: Registry = Registry()\n  }\n}\n"
                                 "enum class Mode { INSTANCE; fun close() {} }\n"},
                   {"p/U.java", "package p;\nclass U {\n  void f() { Store.INSTANCE.close(); }\n"
                                "  void g() { Mode.INSTANCE.close(); }\n}\n"}});
    const auto found = test::reference_edges(g);
    EXPECT_EQ(found.find("U.f -calls[resolved]-> p/util.kt:Store.close\n"), std::string::npos)
        << found;
    EXPECT_NE(found.find("-> p/util.kt:Registry.close\n"), std::string::npos) << found;
    EXPECT_NE(found.find("U.g -calls[resolved]-> p/util.kt:Mode.close\n"), std::string::npos)
        << found;
}

} // namespace
