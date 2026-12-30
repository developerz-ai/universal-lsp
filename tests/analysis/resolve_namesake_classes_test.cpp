// Two classes of one name, each in a file of its own: what a method of one calls by the bare name
// is no method of the other. Where a class is written in several files, it is one.
#include "edge_cases.hpp"
#include "one_save.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

/// `go` of class Till calls `open(1)`, which it does not have; `other` is a file with one that has.
EdgeCase bare(const char* what, const std::string& ext, const std::string& own,
              const std::string& other, const std::string& from, const char* to = "Till.open") {
    return {what,
            {{"t/a" + ext, own}, {"u/b" + ext, other}},
            "t/a" + ext + ":" + from,
            "u/b" + ext + ":" + to,
            "certain"};
}

class Namesakes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Namesakes, HaveMethodsOfTheirOwn) {
    EXPECT_NE(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

INSTANTIATE_TEST_SUITE_P(
    OfTwoClasses, Namesakes,
    ::testing::Values(
        bare("Dart", ".dart", "class Till extends Far { void go() { open(1); } }\n",
             "class Till extends Far { void open(int n) {} }\n", "Till"),
        bare("Scala", ".scala",
             "package t\nclass Till extends Far { def go(): Unit = { open(1) } }\n",
             "package t\nclass Till extends Far { def open(n: Int): Unit = {} }\n", "Till.go"),
        bare("C#", ".cs", "class Till : Far { void Go() { Open(1); } }\n",
             "class Till : Far { public void Open(int n) {} }\n", "Till.Go", "Till.Open"),
        bare("Swift", ".swift", "class Till: Far { func go() { open(1) } }\n",
             "class Till: Far { func open(_ n: Int) {} }\n", "Till.go"),
        bare("Kotlin", ".kt", "class Till : Far() { fun go() { open(1) } }\n",
             "class Till : Far() { fun open(n: Int) {} }\n", "Till.go"),
        bare("Java", ".java", "class Till extends Far { void go() { open(1); } }\n",
             "class Till extends Far { void open(int n) {} }\n", "Till.go"),
        bare("a type in one", ".java", "class Till extends Far { void go() { new Kit(); } }\n",
             "class Till extends Far { static class Kit {} }\n", "Till.go", "Till.Kit")));

class PartsOfAClass : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PartsOfAClass, HaveTheMethodsOfEachOther) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

INSTANTIATE_TEST_SUITE_P(
    InTwoFiles, PartsOfAClass,
    ::testing::Values(bare("Ruby", ".rb", "class Till < Far\n  def go\n    open(1)\n  end\nend\n",
                           "class Till\n  def open(n)\n  end\nend\n", "Till::go", "Till::open"),
                      bare("C#", ".cs", "partial class Till : Far { void Go() { Open(1); } }\n",
                           "partial class Till { public void Open(int n) {} }\n", "Till.Go",
                           "Till.Open"),
                      bare("Swift", ".swift", "class Till: Far { func go() { open(1) } }\n",
                           "extension Till { func open(_ n: Int) {} }\n", "Till.go")));

/// aspnetcore's `class HtmlHelper<TModel> : HtmlHelper`, each in a file of its own: two types to
/// C#, which counts what they take. No class is its own base, nor is a part of it.
const std::string kDesk = "public class Desk {\n  protected int Size;\n"
                          "  public int Open() { return Size; }\n}\n";
const std::string kDeskOf = "public class Desk<T> : Desk {\n"
                            "  public int Bare() { return Open(); }\n"
                            "  public int Field() { return Size; }\n"
                            "  public int Own() { return this.Open(); }\n"
                            "  public int Above() { return base.Open(); }\n}\n";

EdgeCase pair(const char* what, const std::string& from, const std::string& to,
              const std::string& expected) {
    return {what,
            {{"Desk.cs", kDesk},
             {"DeskOfT.cs", kDeskOf},
             {"Use.cs", "class Use {\n  int Of(Desk<int> d) { return d.Open(); }\n"
                        "  int Its(Desk<int> d) { return d.Own(); }\n}\n"}},
            from,
            to,
            expected};
}

class BuiltOnANamesake : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(BuiltOnANamesake, HasWhatThatHas) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

INSTANTIATE_TEST_SUITE_P(
    InCSharp, BuiltOnANamesake,
    ::testing::Values(pair("the base", "DeskOfT.cs:Desk", "Desk.cs:Desk", "certain"),
                      pair("never itself", "DeskOfT.cs:Desk", "DeskOfT.cs:Desk", "none"),
                      pair("a bare call", "DeskOfT.cs:Desk.Bare", "Desk.cs:Desk.Open", "certain"),
                      pair("a bare field", "DeskOfT.cs:Desk.Field", "Desk.cs:Desk.Size", "certain"),
                      pair("this", "DeskOfT.cs:Desk.Own", "Desk.cs:Desk.Open", "certain"),
                      pair("base", "DeskOfT.cs:Desk.Above", "Desk.cs:Desk.Open", "certain"),
                      pair("from outside", "Use.cs:Use.Of", "Desk.cs:Desk.Open", "certain"),
                      pair("from outside, its own", "Use.cs:Use.Its", "DeskOfT.cs:Desk.Own",
                           "certain")));

/// `Go` of the class in Heir.cs to `Open` of the one in Base.cs, which is `Desk` in `space`.
EdgeCase csharp(const char* what, const std::string& heir, const std::string& base,
                const std::string& to, const std::string& expected) {
    return {what,
            {{"Heir.cs", heir}, {"Base.cs", base}},
            "Heir.cs:" + to.substr(0, to.find(' ')),
            "Base.cs:" + to.substr(to.find(' ') + 1),
            expected};
}

const std::string kGo = "{ int Go() { return this.Open(); } }\n";
const std::string kOpen = "{ public int Open() { return 1; } }\n";

INSTANTIATE_TEST_SUITE_P(
    WhereverItIs, BuiltOnANamesake,
    ::testing::Values(
        csharp("the other way round", "class Desk : Desk<int> " + kGo, "class Desk<T> " + kOpen,
               "Desk.Go Desk.Open", "certain"),
        csharp("a part of the class",
               "partial class Desk<T> : Desk " + kGo + "partial class Desk<T> { }\n",
               "class Desk " + kOpen, "Desk.Go Desk.Open", "certain"),
        csharp("one of a using", "using B;\nnamespace A { class Desk<T> : Desk " + kGo + "}\n",
               "namespace B { public class Desk " + kOpen + "}\n", "A.Desk.Go B.Desk.Open",
               "certain"),
        csharp("by its whole name", "namespace A { class Desk<T> : A.Desk " + kGo + "}\n",
               "namespace A { class Desk " + kOpen + "}\n", "A.Desk.Go A.Desk.Open", "certain"),
        csharp("in a class", "partial class Shop { class Desk<T> : Desk " + kGo + "}\n",
               "partial class Shop { class Desk " + kOpen + "}\n", "Shop.Desk.Go Shop.Desk.Open",
               "certain"),
        EdgeCase{"in one file",
                 {{"Desk.cs", "class Desk " + kOpen + "class Desk<T> : Desk " + kGo}},
                 "Desk.cs:Desk.Go",
                 "Desk.cs:Desk.Open",
                 "certain"},
        EdgeCase{"a library's",
                 {{"Desk.cs", "using Lib;\nclass Desk<T> : Desk { }\n"}},
                 "Desk.cs:Desk",
                 "Desk.cs:Desk",
                 "none"},
        // Kotlin: what an import names is nearer than the package, where the class itself is.
        EdgeCase{"Kotlin's import",
                 {{"a/Till.kt", "package a\nopen class Till { fun open() = 1 }\n"},
                  {"b/Till.kt", "package b\nimport a.Till\nclass Till : Till() {\n"
                                "  fun go() = open()\n}\n"}},
                 "b/Till.kt:Till.go",
                 "a/Till.kt:Till.open",
                 "certain"},
        EdgeCase{"Kotlin's import, not itself",
                 {{"a/Till.kt", "package a\nopen class Till { fun open() = 1 }\n"},
                  {"b/Till.kt", "package b\nimport a.Till\nclass Till : Till()\n"}},
                 "b/Till.kt:Till",
                 "b/Till.kt:Till",
                 "none"}));

TEST(NamesakeBases, ThatMayBeAnotherAreNoProof) {
    // Known limit: no fact says how many types a base is given.
    EXPECT_NE(
        test::edge(csharp("one of two", "class Desk<T> : Desk " + kGo + "class Desk<K, V> { }\n",
                          "class Desk " + kOpen, "Desk.Go Desk.Open", "")),
        "certain");
    EXPECT_NE(
        test::edge(csharp(
            "an alias may be nearer",
            "using B;\nusing Desk = C.Desk;\nnamespace A { class Desk<T> : Desk " + kGo + "}\n",
            "namespace B { public class Desk " + kOpen + "}\n", "A.Desk.Go B.Desk.Open", "")),
        "certain");
}

// Known limit, and wrong: `Desk` in the body of `Desk<T>` is the other one, as it is behind its
// `:`.
TEST(NamesakeBases, PinnedTheNameInTheBodyOfTheClassIsTakenForIt) {
    EXPECT_EQ(
        test::edge({"",
                    {{"Desk.cs", kDesk},
                     {"DeskOfT.cs", "class Desk<T> : Desk { Desk Other() { return null; } }\n"}},
                    "DeskOfT.cs:Desk.Other",
                    "DeskOfT.cs:Desk",
                    ""}),
        "certain");
}

class NamesakeSaves : public ::testing::TestWithParam<test::Save> {};

TEST_P(NamesakeSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

INSTANTIATE_TEST_SUITE_P(
    OfTheOther, NamesakeSaves,
    ::testing::Values(
        test::Save{"it goes", {{"Desk.cs", kDesk}, {"DeskOfT.cs", kDeskOf}}, {{"Desk.cs", ""}}},
        test::Save{"it comes",
                   {{"DeskOfT.cs", kDeskOf}, {"Far.cs", "class Far { }\n"}},
                   {{"Desk.cs", kDesk}}},
        test::Save{"it is a part of the class now",
                   {{"One.cs", "partial class Desk<T> : Desk " + kGo},
                    {"Two.cs", "partial class Desk " + kOpen}},
                   {{"Two.cs", "partial class Desk<T> " + kOpen}}}));

} // namespace
