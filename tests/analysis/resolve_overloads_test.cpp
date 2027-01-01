// A class's own method that cannot take a call, or that the call may not name, hides nothing:
// the one it inherits is meant (spark's `checkAnswer(df, answer)` in a suite with a private
// `checkAnswer` of three; spring-boot's `analyzer.analyze(failure)`). Java, Kotlin, C#, Scala.
#include "edge_cases.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;
using Lines = std::vector<std::string>;

/// What the definitions of the file `from` call.
Lines calls(const Files& files, const std::string& from) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    Lines out;
    for (const auto& e : g.dump_edges()) {
        if (e.starts_with(from + ":") && e.find(" -calls") != std::string::npos) {
            out.push_back(e.substr(from.size() + 1));
        }
    }
    return out;
}

struct Case {
    const char* name;
    Files files;
    const char* from;
    Lines wanted;
};

void PrintTo(const Case& c, std::ostream* os) {
    *os << c.name;
}

class Overloads : public testing::TestWithParam<Case> {};

TEST_P(Overloads, TheMethodThatTakesTheCallIsMeant) {
    const auto& c = GetParam();
    EXPECT_EQ(calls(c.files, c.from), c.wanted);
}

std::string name_of(const testing::TestParamInfo<Case>& info) {
    return info.param.name;
}

const char* const kJavaFiles =
    "package shop;\nclass Files {\n  static int copy(int a, int b) { return a; }\n"
    "  int move(int a) { return a; }\n  void all(int a, String... rest) {}\n}\n";
const char* const kJavaUtils =
    "package shop;\nclass Utils extends Files {\n"
    "  static int copy(String u, int a, int b, boolean over) { return a; }\n"
    "  int move(int a, int b) { return a; }\n  void all() {}\n"
    "  int own() { return move(1) + copy(1, 2); }\n}\n";

INSTANTIATE_TEST_SUITE_P(
    Java, Overloads,
    testing::Values(
        Case{"Inherited",
             {{"Files.java", kJavaFiles},
              {"Utils.java", kJavaUtils},
              {"Use.java", "package shop;\nclass Use {\n"
                           "  int fixed() { return Utils.copy(1, 2); }\n"
                           "  int typed(Utils u) { return u.move(1); }\n"
                           "  int near(Utils u) { return u.move(1, 2); }\n"
                           "  void many(Utils u) { u.all(1, \"a\", \"b\"); }\n}\n"}},
             "Use.java",
             {"Use.fixed -calls[resolved]-> Files.java:Files.copy",
              "Use.many -calls[resolved]-> Files.java:Files.all",
              "Use.near -calls[resolved]-> Utils.java:Utils.move",
              "Use.typed -calls[resolved]-> Files.java:Files.move"}},
        Case{"Bare",
             {{"Files.java", kJavaFiles}, {"Utils.java", kJavaUtils}},
             "Utils.java",
             {"Utils.own -calls[resolved]-> Files.java:Files.copy",
              "Utils.own -calls[resolved]-> Files.java:Files.move"}},
        Case{"OneOfItsOwn",
             {{"Use.java", "class Use {\n  void run() { put(1); }\n  void put(int a) {}\n"
                           "  void put(int a, int b) {}\n}\n"}},
             "Use.java",
             {"Use.run -calls[resolved]-> Use.java:Use.put"}},
        Case{"OutOfAnInnerClass",
             {{"Use.java", "class Base { void put(int a) {} }\nclass Use {\n"
                           "  void put(int a) {}\n  class In extends Base {\n"
                           "    void put(int a, int b) {}\n    void run() { put(1); }\n  }\n}\n"}},
             "Use.java",
             {"Use.In.run -calls[resolved]-> Use.java:Base.put"}},
        // KVStoreIterator.next(int) of spark, FailureAnalyzer and JarUrlClassLoader of spring-boot.
        Case{"OfALibrarysBase",
             {{"Rows.java", "package shop;\nimport java.util.Iterator;\n"
                            "abstract class Rows implements Iterator<Row> {\n"
                            "  abstract Row next(int max);\n}\nclass Row {}\n"},
              {"Bad.java", "package shop;\nclass Bad extends RuntimeException {\n"
                           "  private static String getMessage(int code) { return \"\"; }\n}\n"},
              {"Use.java", "package shop;\nclass Use {\n"
                           "  void one(Rows rows) { rows.next(); }\n"
                           "  void two(Bad bad) { bad.getMessage(); }\n}\n"}},
             "Use.java",
             {"Use.one -calls_candidate[heuristic of 1]-> Rows.java:Rows.next"}},
        // `total` took one argument until now: who still passes one is who has to change.
        Case{"ItsParametersWereChanged",
             {{"Till.java", "package shop;\nimport org.lib.Base;\nclass Till extends Base {\n"
                            "  int total(int a, int b) { return a; }\n}\n"},
              {"Use.java", "package shop;\nclass Use {\n"
                           "  int one(Till till) { return till.total(1); }\n"
                           "  int two(Till till) { return till.total(1, 2); }\n}\n"}},
             "Use.java",
             {"Use.one -calls_candidate[heuristic of 1]-> Till.java:Till.total",
              "Use.two -calls[resolved]-> Till.java:Till.total"}},
        Case{"OfTheRoot",
             {{"Row.java", "class Row {\n  String toString(int width) { return \"\"; }\n"
                           "  String one() { return this.toString(); }\n"
                           "  String two(Row r) { return r.toString(); }\n}\n"}},
             "Row.java",
             {}},
        Case{"PrivateElsewhere",
             {{"Base.java", "package shop;\nclass Base { String kind() { return \"\"; } }\n"},
              {"Low.java", "package shop;\nclass Low extends Base {\n"
                           "  private static String kind(Object... of) { return \"\"; }\n"
                           "  static class In { String own(Low l) { return l.kind(1); } }\n}\n"},
              {"Use.java", "package shop;\nclass Use {\n"
                           "  String run(Low low) { return low.kind(); }\n}\n"}},
             "Use.java",
             {"Use.run -calls[resolved]-> Base.java:Base.kind"}},
        Case{"PrivateInTheSameFile",
             {{"Low.java", "package shop;\nclass Low {\n"
                           "  private static String kind(Object... of) { return \"\"; }\n"
                           "  static class In { String own(Low l) { return l.kind(1); } }\n}\n"}},
             "Low.java",
             {"Low.In.own -calls[resolved]-> Low.java:Low.kind"}},
        // While the code is being changed: every base is here, and none takes the call.
        Case{"NoneTakesIt",
             {{"Use.java", "class Files { int move(int a, int b) { return a; } }\nclass Use {\n"
                           "  int run(Files f) { return f.move(1); }\n}\n"}},
             "Use.java",
             {"Use.run -calls_candidate[heuristic of 1]-> Use.java:Files.move"}},
        Case{"AChain",
             {{"Use.java", "class Box {\n  Box put(int a) { return this; }\n"
                           "  Box put(int a, int b) { return this; }\n}\nclass Use {\n"
                           "  void run(Box b) { b.put(1, 2); }\n}\n"}},
             "Use.java",
             {"Use.run -calls[resolved]-> Use.java:Box.put"}}),
    name_of);

INSTANTIATE_TEST_SUITE_P(
    Kotlin, Overloads,
    testing::Values(
        Case{"Inherited",
             {{"a.kt", "package shop\nopen class Files {\n  fun move(a: Int): Int = a\n"
                       "  fun each(a: Int, run: (Int) -> Unit) {}\n}\n"
                       "class Utils : Files() {\n  fun move(a: Int, b: Int): Int = a\n"
                       "  fun each(a: Int) {}\n}\n"
                       "class Use {\n  fun go(u: Utils): Int = u.move(1)\n"
                       "  fun block(u: Utils) { u.each(1) { x -> x } }\n}\n"}},
             "a.kt",
             {"Use.block -calls[resolved]-> a.kt:Files.each",
              "Use.go -calls[resolved]-> a.kt:Files.move"}},
        // An override does not repeat the defaults.
        Case{"DefaultOfTheBase",
             {{"a.kt", "package shop\nopen class Base { open fun put(a: Int, b: Int = 1) {} }\n"
                       "class Low : Base() { override fun put(a: Int, b: Int) {} }\n"
                       "class Use { fun go(l: Low) { l.put(1) } }\n"}},
             "a.kt",
             {"Use.go -calls[resolved]-> a.kt:Low.put"}},
        Case{"OverrideOfAnother",
             {{"a.kt", "package shop\nopen class Base {\n  fun analyze(t: Int): Int = 0\n"
                       "  open fun analyze(t: Int, c: Int): Int = 1\n}\n"
                       "class Low : Base() { override fun analyze(t: Int, c: Int): Int = 2 }\n"
                       "class Use { fun go(l: Low): Int = l.analyze(1) }\n"}},
             "a.kt",
             {"Use.go -calls[resolved]-> a.kt:Base.analyze"}},
        // ktor's CallLoggingTest: the inner one is the property of the class around the block.
        Case{"OfABlocksObject",
             {{"a.kt", "package shop\nclass Env\n"
                       "class App { fun environment(block: Env.() -> Unit) {} }\n"
                       "fun testApp(block: App.() -> Unit) {}\nclass LoggingTest {\n"
                       "  private val environment: Env.() -> Unit = { }\n"
                       "  fun logs() = testApp { environment { environment() } }\n"
                       "  fun other() = testApp { environment { } }\n}\n"}},
             "a.kt",
             {"LoggingTest.logs -calls[resolved]-> a.kt:App.environment",
              "LoggingTest.logs -calls[resolved]-> a.kt:LoggingTest.environment",
              "LoggingTest.logs -calls[resolved]-> a.kt:testApp",
              "LoggingTest.other -calls[resolved]-> a.kt:App.environment",
              "LoggingTest.other -calls[resolved]-> a.kt:testApp"}},
        Case{"AnExtension",
             {{"a.kt", "package shop\nclass Till { fun add() {} }\n"
                       "class Use {\n  fun go(t: Till) { t.add(1) }\n"
                       "  fun own(t: Till) { t.add() }\n}\n"},
              {"b.kt", "package shop\nfun Till.add(n: Int) {}\n"}},
             "a.kt",
             {"Use.go -calls[resolved]-> b.kt:Till.add",
              "Use.own -calls[resolved]-> a.kt:Till.add"}}),
    name_of);

INSTANTIATE_TEST_SUITE_P(
    CSharp, Overloads,
    testing::Values(
        Case{"Inherited",
             {{"a.cs", "namespace Shop;\nclass Files {\n"
                       "  public static int Copy(int a, int b) { return a; }\n"
                       "  public int Move(int a) { return a; }\n}\nclass Utils : Files {\n"
                       "  static int Copy(string u, int a, int b, bool o) { return a; }\n"
                       "  public int Move(int a, int b) { return a; }\n}\nclass Use {\n"
                       "  int Run() { return Utils.Copy(1, 2); }\n"
                       "  int Go(Utils u) { return u.Move(1); }\n}\n"}},
             "a.cs",
             {"Shop.Use.Go -calls[resolved]-> a.cs:Shop.Files.Move",
              "Shop.Use.Run -calls[resolved]-> a.cs:Shop.Files.Copy"}},
        Case{"OfALibrarysBase",
             {{"a.cs", "using System.IO;\npublic class Low : MemoryStream {\n"
                       "  protected override void Dispose(bool disposing) { }\n}\n"
                       "public class Use { public void Run(Low low) => low.Dispose(); }\n"}},
             "a.cs",
             {"Use.Run -calls_candidate[heuristic of 1]-> a.cs:Low.Dispose"}},
        // The value before the dot is no argument.
        Case{"AnExtension",
             {{"a.cs", "namespace Shop;\npublic class Till { public void Add(int a) { } }\n"
                       "public static class Ext {\n"
                       "  public static void Add(this Till t, int a, int b) { }\n}\n"
                       "public class Use { void Run(Till t) { t.Add(1, 2); } }\n"}},
             "a.cs",
             {"Shop.Use.Run -calls[resolved]-> a.cs:Shop.Ext.Add"}}),
    name_of);

INSTANTIATE_TEST_SUITE_P(
    Scala, Overloads,
    testing::Values(
        Case{"Inherited",
             {{"a.scala", "trait Files { def copy(a: Int, b: Int): Int = a }\n"
                          "object Utils extends Files {\n"
                          "  private def copy(u: String, a: Int, b: Int, o: Boolean): Int = a\n"
                          "  def fetch(): Int = copy(\"u\", 1, 2, true)\n}\n"
                          "class Use { def run(): Int = Utils.copy(1, 2) }\n"}},
             "a.scala",
             {"Use.run -calls[resolved]-> a.scala:Files.copy",
              "Utils.fetch -calls[resolved]-> a.scala:Utils.copy"}},
        // The first list counts, a block is one argument, and what a call may leave out.
        Case{"Lists",
             {{"a.scala",
               "class Base { def check(a: Int)(f: Int => Int): Int = a\n"
               "  def show(a: Int, b: Int = 1, cs: Int*): Int = a }\n"
               "class Low extends Base {\n  def check(a: Int, b: Int)(f: Int => Int): Int = a\n"
               "  def show(): Int = 0\n  def one(): Int = check(1) { x => x }\n"
               "  def two(): Int = show(1, 2, 3, 4)\n}\n"}},
             "a.scala",
             {"Low.one -calls[resolved]-> a.scala:Base.check",
              "Low.two -calls[resolved]-> a.scala:Base.show"}}),
    name_of);

/// How sure `low.put(<passed>)` is of the `put` of Base and of that of Low, which is built on it:
/// each says in its own file what its `Date` is.
Lines puts(const std::string& base, const std::string& low, const std::string& passed = "at") {
    const Files files{{"Base.java", "package shop;\n" + base + "\n"},
                      {"Low.java", "package shop;\n" + low + "\n"},
                      {"Use.java", "package shop;\nclass Use {\n"
                                   "  void run(Low low, Object at) { low.put(" +
                                       passed + "); }\n}\n"}};
    return {test::edge({"", files, "Use.java:Use.run", "Base.java:Base.put", ""}),
            test::edge({"", files, "Use.java:Use.run", "Low.java:Low.put", ""})};
}

const Lines kEither{"candidate", "candidate"};
const Lines kItsOwn{"none", "certain"};

// Neither `Date` is here. Where each file opens packages of its own they are two types, and a
// method that takes the one stands beside the one that takes the other.
TEST(OverloadsInJava, ANameOfTwoPackagesIsTwoTypes) {
    const std::string base = "class Base { void put(Date at) {} }";
    const std::string low = "class Low extends Base { void put(Date at) {} }";
    const std::string util = "import java.util.*;\n";
    const std::string sql = "import java.sql.*;\n";
    EXPECT_EQ(puts(util + base, sql + low), kEither);
    EXPECT_EQ(puts("import java.util.Date;\n" + base, sql + low), kEither);
    EXPECT_EQ(puts(util + base, util + low), kItsOwn);
    // Which of them has a `Date` nothing says: `java.sql` may, which one of the two opens.
    const std::string time = "import java.time.*;\n";
    EXPECT_EQ(puts(util + base, sql + util + low), kEither);
    EXPECT_EQ(puts(util + time + base, sql + time + low), kEither);
    EXPECT_EQ(puts(util + time + base, time + util + low), kItsOwn);
    EXPECT_EQ(puts("import java.util.Date;\n" + base, util + low), kItsOwn);
    EXPECT_EQ(puts(base, util + low), kItsOwn) << "nothing says that they are two";
    // What Java itself has, and what the class is given, are of no package.
    EXPECT_EQ(puts(util + "class Base { void put(String at) {} }",
                   sql + "class Low extends Base { void put(String at) {} }"),
              kItsOwn);
    EXPECT_EQ(puts(util + "class Base<T> { void put(T at) {} }",
                   sql + "class Low<T> extends Base<T> { void put(T at) {} }"),
              kItsOwn);
    // Nor is what the workspace has, whichever packages are open beside it.
    EXPECT_EQ(puts(util + "class Base<T> { void put(T at, Row of) {} }\nclass Row { }",
                   sql + "class Low<T> extends Base<T> { void put(T at, Row of) {} }", "at, at"),
              kItsOwn);
    // One letter is not always a variable.
    EXPECT_EQ(puts(util + "class Base { void put(X at) {} }",
                   sql + "class Low extends Base { void put(X at) {} }"),
              kEither);
}

// `java.util.List` is the type that `import java.util.List;` names.
TEST(OverloadsInJava, ATypeByItsWholeNameIsTheOneThatIsImported) {
    const std::string base = "import java.util.List;\nclass Base { void put(List at) {} }";
    EXPECT_EQ(puts(base, "class Low extends Base { void put(java.util.List at) {} }"), kItsOwn);
    EXPECT_EQ(puts(base, "class Low extends Base { void put(org.lib.List at) {} }"), kEither);
}

// `private[shop]` is seen in all of the package.
// What a call passes is asked of it alone. `make` is not here, so what `box()` gives is looked
// for where `put(1, 2)` is resolved, and `box` takes no two arguments.
TEST(OverloadsInKotlin, ACallOnTheWayPassesWhatItPasses) {
    const auto found = calls({{"a.kt", "package shop\nclass Till\nclass Use {\n"
                                       "  private fun Till.box() = make { size = 1 }\n"
                                       "  fun Till.run() {\n    box().put(1, 2).apply {\n"
                                       "      check(1, 2)\n      put(3, 4)\n    }\n  }\n}\n"}},
                             "a.kt");
    EXPECT_EQ(found, Lines{"Use.run -calls[resolved]-> a.kt:Use.box"});
}

TEST(OverloadsInScala, AQualifiedPrivateIsNone) {
    EXPECT_EQ(
        calls({{"a.scala", "package shop\nobject Low {\n"
                           "  private[shop] def put(a: Int): Int = a\n"
                           "  private def get(a: Int): Int = a\n}\n"},
               {"b.scala", "package shop\nclass Use {\n"
                           "  def one(): Int = Low.put(1)\n  def two(): Int = Low.get(1)\n}\n"}},
              "b.scala"),
        Lines{"Use.one -calls[resolved]-> a.scala:Low.put"});
}

} // namespace
