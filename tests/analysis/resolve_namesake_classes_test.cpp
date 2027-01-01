// Two classes of one name, each in a file of its own: what a method of one calls by the bare name
// is no method of the other. Where a class is written in several files, it is one.
#include "edge_cases.hpp"
#include "one_save.hpp"

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;
using Files = std::map<std::string, std::string>;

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
        csharp("in the class around that",
               "partial class Shop { class Till { class Desk<T> : Desk " + kGo + "} }\n",
               "partial class Shop { class Desk " + kOpen + "}\n",
               "Shop.Till.Desk.Go Shop.Desk.Open", "certain"),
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

const std::string kSdk = "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n";
const std::string kSeesLib = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                             "<ProjectReference Include=\"..\\Lib\\Lib.csproj\" />"
                             "</ItemGroup></Project>\n";

TEST(NamesakeBases, ABaseOfAnotherArityDoesNotCompete) {
    const std::string heir = "class Desk<T> : Desk {\n  int Go() { return this.Open(); }\n"
                             "  int Bare() { return Open(); }\n"
                             "  int Of(Desk<T> d) { return d.Open(); }\n}\n";
    const auto said = [&](const std::string& own, bool projects, const std::string& method,
                          const std::string& of) {
        Files files{{"App/Heir.cs", own}, {"Lib/Desk.cs", "public class Desk " + kOpen}};
        if (projects) {
            files["App/App.csproj"] = kSeesLib;
            files["Lib/Lib.csproj"] = kSdk;
        }
        return test::edge({"", files, "App/Heir.cs:Desk." + method, of + ":Desk.Open", ""});
    };
    const std::string without = "class Desk<K, V> { }\n";
    const std::string with = "class Desk<K, V> " + kOpen;
    for (const bool projects : {false, true}) {
        EXPECT_EQ(said(heir + without, projects, "Go", "Lib/Desk.cs"), "certain") << projects;
        EXPECT_EQ(said(without + heir, projects, "Go", "Lib/Desk.cs"), "certain") << projects;
        for (const std::string method : {"Go", "Bare", "Of"}) {
            for (const auto& own : {heir + with, with + heir}) {
                SCOPED_TRACE(method + (projects ? " in projects\n" : "\n") + own);
                EXPECT_EQ(said(own, projects, method, "Lib/Desk.cs"), "certain");
                EXPECT_EQ(said(own, projects, method, "App/Heir.cs"), "none");
            }
        }
    }
}

// Nor is one of a nearer class, namespace or project: `Desk` is the plain one, further out.
TEST(NamesakeBases, ATypeOfAnotherArityDoesNotHideTheBase) {
    const std::string heir = "class Desk<T> : Desk { }\n";
    const std::string third = "class Desk<K, V> { }\n";
    const std::string desk = "public class Desk { }\n";
    const auto files =
        std::vector<Files>{{{"Heir.cs", "class Shop { " + heir + third + "}\n"}, {"Desk.cs", desk}},
                           {{"Heir.cs", "class Shop { class Till { " + heir + "} " + third + "}\n"},
                            {"Desk.cs", desk}},
                           {{"Heir.cs", "using B;\nnamespace A { " + heir + third + "}\n"},
                            {"Desk.cs", "namespace B { " + desk + "}\n"}},
                           {{"App/App.csproj", kSeesLib},
                            {"App/Heir.cs", heir + third},
                            {"Lib/Lib.csproj", kSdk},
                            {"Lib/Desk.cs", desk}}};
    for (const auto& each : files) {
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, each);
        const auto edges = test::reference_edges(g);
        EXPECT_NE(edges.find("extends"), std::string::npos) << edges;
        EXPECT_NE(edges.find("-extends["), std::string::npos) << edges;
    }
    // Two classes `Shop`, no parts of one: what is in the other is not seen.
    EXPECT_EQ(test::edge({"",
                          {{"Heir.cs", "class Shop { " + heir + "}\n"},
                           {"Desk.cs", "class Shop { " + desk + "}\n"}},
                          "Heir.cs:Shop.Desk",
                          "Desk.cs:Shop.Desk",
                          ""}),
              "none");
}

// Behind another name than its own a base is the nearest, as any type is: no class is passed over.
TEST(NamesakeBases, OfAClassWithAnotherNameTheNearestIsMeant) {
    const std::string desk = "class Desk " + kOpen;
    const std::string heir = "namespace A { class Till : Desk " + kGo + "}\n";
    const std::string near = "namespace A { " + desk + "}\n";
    const auto said = [](const Files& files, const std::string& to) {
        return test::edge({"", files, "Till.cs:A.Till.Go", to, ""});
    };
    const Files one{{"Till.cs", desk + near + heir}};
    EXPECT_EQ(said(one, "Till.cs:A.Desk.Open"), "certain");
    EXPECT_EQ(said(one, "Till.cs:Desk.Open"), "none");
    const Files several{{"Till.cs", heir}, {"Near.cs", near}, {"Desk.cs", desk}};
    EXPECT_EQ(said(several, "Near.cs:A.Desk.Open"), "certain");
    EXPECT_EQ(said(several, "Desk.cs:Desk.Open"), "none");
}

// What is nearer hides another `Desk` of as many types: one of a project that is not referenced,
// and what another part of the class has.
TEST(NamesakeBases, OneOfItsOwnFileIsMeantWhereNoOtherCanBe) {
    const std::string body = "class Desk { public static int Open() { return 1; } }\n";
    const std::string own = body + "class Desk<T> { int Go() { return Desk.Open(); } }\n";
    EXPECT_EQ(test::edge({"",
                          {{"App/App.csproj", kSdk},
                           {"App/Desk.cs", own},
                           {"Far/Far.csproj", kSdk},
                           {"Far/Desk.cs", body}},
                          "App/Desk.cs:Desk.Go",
                          "App/Desk.cs:Desk.Open",
                          ""}),
              "certain");
    EXPECT_EQ(test::edge({"",
                          {{"Desk.cs", "partial " + own},
                           {"More.cs", "partial class Desk {\n  public static int Open(string s) "
                                       "{ return 1; }\n}\n"}},
                          "Desk.cs:Desk.Go",
                          "Desk.cs:Desk.Open",
                          ""}),
              "certain");
}

TEST(NamesakeBases, OnlyTheWrittenOwnerSuppliesStaticAndInstanceMembers) {
    const Files files{
        {"Plain.cs", "namespace Shop { class Till { public static int Read() => 0; "
                     "public int Get() => 0; } }"},
        {"Generic.cs", "namespace Shop { class Till<T> { public static int Read() => 1; "
                       "public int Get() => 1; public static int Missing() => 2; "
                       "public int Absent() => 2; } }"},
        {"Use.cs", "class Use { int A() => Shop.Till.Read(); "
                   "int B() => Shop.Till<int>.Read(); int C(Shop.Till t) => t.Get(); "
                   "int D(Shop.Till<int> t) => t.Get(); int E() => Shop.Till.Missing(); "
                   "int F(Shop.Till t) => t.Absent(); }"}};
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto said = [&](const char* from, const char* to) {
        return test::edge({"", {}, from, to, ""}, g);
    };
    EXPECT_EQ(said("Use.cs:Use.A", "Plain.cs:Shop.Till.Read"), "certain");
    EXPECT_EQ(said("Use.cs:Use.A", "Generic.cs:Shop.Till.Read"), "none");
    EXPECT_EQ(said("Use.cs:Use.B", "Generic.cs:Shop.Till.Read"), "certain");
    EXPECT_EQ(said("Use.cs:Use.B", "Plain.cs:Shop.Till.Read"), "none");
    EXPECT_EQ(said("Use.cs:Use.C", "Plain.cs:Shop.Till.Get"), "certain");
    EXPECT_EQ(said("Use.cs:Use.C", "Generic.cs:Shop.Till.Get"), "none");
    EXPECT_EQ(said("Use.cs:Use.D", "Generic.cs:Shop.Till.Get"), "certain");
    EXPECT_EQ(said("Use.cs:Use.D", "Plain.cs:Shop.Till.Get"), "none");
    EXPECT_EQ(said("Use.cs:Use.E", "Generic.cs:Shop.Till.Missing"), "none");
    EXPECT_EQ(said("Use.cs:Use.F", "Generic.cs:Shop.Till.Absent"), "none");
}

// The parts of a class are of one assembly: one that references another has a `Till` of its own.
TEST(NamesakeBases, NoPartOfAClassIsInAReferencedProject) {
    for (const std::string call : {"Open()", "this.Open()"}) {
        const auto said = [&](const std::string& lib, const std::string& to) {
            return test::edge(
                {"",
                 {{"App/App.csproj", lib == "Lib" ? kSeesLib : kSdk},
                  {"App/Base.cs", "public class Base " + kOpen},
                  {"App/Till.cs",
                   "public partial class Till : Base { int Go() { return " + call + "; } }\n"},
                  {"Lib/Lib.csproj", kSdk},
                  {lib + "/More.cs", "public partial class Till " + kOpen}},
                 "App/Till.cs:Till.Go",
                 to,
                 ""});
        };
        EXPECT_EQ(said("Lib", "App/Base.cs:Base.Open"), "certain") << call;
        EXPECT_EQ(said("Lib", "Lib/More.cs:Till.Open"), "none") << call;
        EXPECT_EQ(said("App", "App/More.cs:Till.Open"), "certain") << call;
    }
}

// `using A = B;` stands for the name alone: it says nothing of `C.A`, and something of `A.C`.
TEST(NamesakeBases, AnAliasOfTheFirstNameMayBeNearer) {
    const auto said = [](const std::string& usings, const std::string& head,
                         const std::string& of = "B") {
        return test::edge(csharp(
            "", usings + "namespace A {\n  using Shop = C;\n  class " + head + " " + kGo + "}\n",
            "namespace " + of + " { public class Desk " + kOpen + "}\n",
            "A." + head.substr(0, 4) + ".Go " + of + ".Desk.Open", ""));
    };
    EXPECT_NE(said("using B;\nusing Desk = C.Desk;\n", "Desk<T> : Desk"), "certain");
    EXPECT_EQ(said("using Desk = C.Desk;\n", "Desk<T> : B.Desk"), "certain");
    EXPECT_EQ(said("using Desk = C.Desk;\n", "Till : B.Desk"), "certain");
    EXPECT_NE(said("", "Desk<T> : Shop.Desk", "Shop"), "certain");
    EXPECT_NE(said("", "Till : Shop.Desk", "Shop"), "certain");
}

TEST(NamesakeBases, BareTypeInTheBodyDoesNotNameTheGenericClass) {
    const std::string of_t = "class Desk<T> : Desk { Desk Other() { return null; } }\n";
    const std::string use = "class Use { Desk Other() { return null; } }\n";
    EXPECT_EQ(test::edge({"",
                          {{"Desk.cs", kDesk}, {"DeskOfT.cs", of_t}},
                          "DeskOfT.cs:Desk.Other",
                          "Desk.cs:Desk",
                          ""}),
              "certain");
    EXPECT_EQ(test::edge({"",
                          {{"Desk.cs", kDesk}, {"DeskOfT.cs", of_t + use}},
                          "DeskOfT.cs:Use.Other",
                          "Desk.cs:Desk",
                          ""}),
              "certain");
    EXPECT_EQ(test::edge({"",
                          {{"App/App.csproj", kSeesLib},
                           {"App/DeskOfT.cs", of_t},
                           {"App/Use.cs", use},
                           {"Lib/Lib.csproj", kSdk},
                           {"Lib/Desk.cs", kDesk}},
                          "App/Use.cs:Use.Other",
                          "Lib/Desk.cs:Desk",
                          ""}),
              "certain");
}

TEST(NamesakeBases, OnlyTheWrittenBaseCanSupplyTheMember) {
    for (const std::string receiver : {"this", "base"}) {
        SCOPED_TRACE(receiver);
        const auto open = [&](const std::string& base, const std::string& target) {
            return test::edge(
                {"",
                 {{"Heir.cs", "class Desk<T> : Desk<T, int> { int Go() { return " + receiver +
                                  ".Open(); } }\nclass Desk<K, V> : " + base + " { }\n"},
                  {"Till.cs", "class Till " + kOpen + "class Lamp { }\n"},
                  {"Desk.cs", kDesk}},
                 "Heir.cs:Desk.Go",
                 target,
                 ""});
        };
        EXPECT_EQ(open("Lib.Base", "Desk.cs:Desk.Open"), "none");
        EXPECT_EQ(open("Till", "Desk.cs:Desk.Open"), "none");
        EXPECT_EQ(open("Lamp", "Desk.cs:Desk.Open"), "none");
        EXPECT_EQ(open("Lamp", "Till.cs:Till.Open"), "none");
        EXPECT_EQ(open("Till", "Till.cs:Till.Open"), "certain");
        EXPECT_EQ(open("Desk", "Desk.cs:Desk.Open"), "certain");
    }
}

const std::string kHeirOfThird =
    "class Desk<T> : Desk<T, int> " + kGo + "class Desk<A, B, C> { }\n";
const std::string kThird = "class Desk<K, V> { }\n";
const std::string kThirdOfDesk = "class Desk<K, V> : Desk { }\n";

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
        test::Save{"a third comes, with a method of the name",
                   {{"Desk.cs", kDesk}, {"Heir.cs", kHeirOfThird}},
                   {{"DeskOfTwo.cs", "public class Desk<K, V> " + kOpen}}},
        test::Save{"the matching base inherits a member",
                   {{"Desk.cs", kDesk}, {"Third.cs", kThird}, {"Heir.cs", kHeirOfThird}},
                   {{"Third.cs", kThirdOfDesk}}},
        test::Save{"and is not any more",
                   {{"Desk.cs", kDesk}, {"Third.cs", kThirdOfDesk}, {"Heir.cs", kHeirOfThird}},
                   {{"Third.cs", kThird}}},
        test::Save{"what a third is built on has the method",
                   {{"Desk.cs", kDesk},
                    {"Till.cs", "class Till { }\n"},
                    {"Third.cs", "class Desk<K, V> : Till { }\n"},
                    {"Heir.cs", kHeirOfThird}},
                   {{"Till.cs", "class Till " + kOpen}}},
        test::Save{"a third goes",
                   {{"Desk.cs", kDesk},
                    {"Heir.cs", kHeirOfThird},
                    {"DeskOfTwo.cs", "public class Desk<K, V> " + kOpen}},
                   {{"DeskOfTwo.cs", ""}}},
        test::Save{"it is a part of the class now",
                   {{"One.cs", "partial class Desk<T> : Desk " + kGo},
                    {"Two.cs", "partial class Desk " + kOpen}},
                   {{"Two.cs", "partial class Desk<T> " + kOpen}}}));

} // namespace
