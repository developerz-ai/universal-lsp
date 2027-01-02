// Which of its bases a class has a member from: the last trait of Scala and mixin of Dart, PHP's
// trait before the class above, and what a base that is not in the index may hide.
#include "edge_cases.hpp"
#include "one_save.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class BaseOrder : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(BaseOrder, IsTheOneOfTheLanguage) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `Till.go` calls `shut()`; whose it is.
EdgeCase whose(const char* what, const std::string& file, const std::string& text,
               const std::string& owner, const char* expected = "certain",
               const std::string& from = "Till.go") {
    return {what, {{file, text}}, file + ":" + from, file + ":" + owner + ".shut", expected};
}

const std::string kScala = "trait Up { def shut(): Unit }\n"
                           "class Low extends Up { override def shut(): Unit = {} }\n"
                           "trait Mix extends Up { override def shut(): Unit = {} }\n"
                           "trait Max extends Up { override def shut(): Unit = {} }\n"
                           "trait Far2 extends Up\n"
                           "class Base { def shut(): Unit = {} }\n";

EdgeCase scala(const char* what, const std::string& till, const std::string& owner,
               const char* expected = "certain") {
    return whose(what, "a.scala", kScala + till + "\n", owner, expected);
}

INSTANTIATE_TEST_SUITE_P(
    OfScala, BaseOrder,
    ::testing::Values(
        scala("the last trait's", "class Till extends Low with Mix { def go() = { shut() } }",
              "Mix"),
        scala("and not the first's", "class Till extends Low with Mix { def go() = { shut() } }",
              "Low", "none"),
        scala("of two traits too",
              "class Till extends Low with Mix with Max { def go() = { shut() } }", "Max"),
        scala("super's", "class Till extends Low with Mix { def go() = { super.shut() } }", "Mix"),
        scala("what the class says before what a trait of its own only asks for",
              "class Till extends Low with Up { def go() = { shut() } }", "Low"),
        scala("a trait that has it from the same one",
              "class Till extends Low with Far2 { def go() = { shut() } }", "Low"),
        scala("what is written before what is asked for, in no relation",
              "class Till extends Base with Up { def go() = { shut() } }", "Base"),
        scala("one behind a base that is not here",
              "class Till extends Gone with Mix { def go() = { shut() } }", "Mix"),
        // What `Up` was the first to have no library's trait can have again.
        scala("one before it", "class Till extends Mix with Gone { def go() = { shut() } }", "Mix"),
        scala("super's before it",
              "class Till extends Mix with Gone { def go() = { super.shut() } }", "Mix")));

/// Act and Gone may be built on one class of a library, `Actor`, whose `shut` both write again.
EdgeCase of_library(const char* what, const std::string& till, const std::string& owner,
                    const char* expected = "certain") {
    return scala(what,
                 "trait Act extends Actor { override def shut(): Unit = {} }\n"
                 "trait Own extends Up with Actor { override def shut(): Unit = {} }\n"
                 "trait New extends Actor { def shut(): Unit = {} }\n" +
                     till,
                 owner, expected);
}

INSTANTIATE_TEST_SUITE_P(
    OfScalaUnderATraitThatIsNotHere, BaseOrder,
    ::testing::Values(
        of_library("super's is that trait's, if it has one",
                   "class Till extends Act with Gone { def go() = { super.shut() } }", "Act",
                   "candidate"),
        of_library("further up as well",
                   "trait Low2 extends Act with Gone\n"
                   "class Till extends Low2 { def go() = { super.shut() } }",
                   "Act", "candidate"),
        of_library("not where it stands behind",
                   "class Till extends Gone with Act { def go() = { super.shut() } }", "Act"),
        of_library("nor where it is among those that Act is built on",
                   "class Till extends Act with Actor { def go() = { super.shut() } }", "Act"),
        of_library("nor what a class here was the first to have",
                   "class Till extends Own with Gone { def go() = { super.shut() } }", "Own"),
        of_library("nor one that does not say `override`",
                   "class Till extends New with Gone { def go() = { super.shut() } }", "New"),
        // Known limit: it may be Gone's.
        of_library("a bare use is taken for Act's",
                   "class Till extends Act with Gone { def go() = { shut() } }", "Act"),
        EdgeCase{"a trait that is one of two here may have any",
                 {{"a.scala", "package shop\ntrait Mix { def shut(): Unit = {} }\n"
                              "class Till extends Mix with Two { def go() = { shut() } }\n"},
                  {"b.scala", "package shop\ntrait Two { }\n"},
                  {"c.scala", "package shop\ntrait Two { override def shut(): Unit = {} }\n"}},
                 "a.scala:Till.go",
                 "a.scala:Mix.shut",
                 "candidate"}));

class BaseOrderSaves : public ::testing::TestWithParam<test::Save> {};

TEST_P(BaseOrderSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

const std::string kAct =
    "package shop\ntrait Act extends Actor { override def shut(): Unit = {} }\n";
const std::string kOnAct = "package shop\nclass Till extends Act with Gone {\n"
                           "  def go() = { super.shut() }\n}\n";

INSTANTIATE_TEST_SUITE_P(
    OfScala, BaseOrderSaves,
    ::testing::Values(
        test::Save{
            "it does not say `override` any more",
            {{"Act.scala", kAct}, {"Till.scala", kOnAct}},
            {{"Act.scala", "package shop\ntrait Act extends Actor { def shut(): Unit = {} }\n"}}},
        test::Save{"it is built on no library's",
                   {{"Act.scala", kAct}, {"Till.scala", kOnAct}},
                   {{"Act.scala", "package shop\ntrait Act { override def shut(): Unit = {} }\n"}}},
        test::Save{
            "what it is built on has it",
            {{"Act.scala", "package shop\ntrait Act extends Up { override def shut(): Unit = {} "
                           "}\n"},
             {"Up.scala", "package shop\ntrait Up extends Actor { }\n"},
             {"Till.scala", kOnAct}},
            {{"Up.scala", "package shop\ntrait Up extends Actor { def shut(): Unit }\n"}}},
        test::Save{"the trait comes",
                   {{"Act.scala", kAct}, {"Till.scala", kOnAct}},
                   {{"Gone.scala", "package shop\ntrait Gone { }\n"}}},
        test::Save{"another of its name comes",
                   {{"Act.scala", kAct},
                    {"Gone.scala", "package shop\ntrait Gone { }\n"},
                    {"Till.scala", kOnAct}},
                   {{"More.scala", "package shop\ntrait Gone { }\n"}}}));

const std::string kDart = "class Low { void shut() {} }\n"
                          "mixin Mix { void shut() {} }\n"
                          "mixin Max { void shut() {} }\n";

EdgeCase dart(const char* what, const std::string& till, const std::string& owner,
              const char* expected = "certain") {
    return whose(what, "a.dart", kDart + till + "\n", owner, expected, "Till");
}

INSTANTIATE_TEST_SUITE_P(
    OfDart, BaseOrder,
    ::testing::Values(
        dart("the last mixin's", "class Till extends Low with Mix, Max { void go() { shut(); } }",
             "Max"),
        dart("and not the class's", "class Till extends Low with Mix { void go() { shut(); } }",
             "Low", "none"),
        dart("what a mixin asks for is the class's",
             "mixin Ask { void shut(); }\n"
             "class Till extends Low with Ask { void go() { shut(); } }",
             "Low"),
        dart("or of one that is not here",
             "mixin Ask { void shut(); }\n"
             "class Till extends Gone with Ask { void go() { shut(); } }",
             "Ask", "candidate"),
        dart("and an interface that is not here writes nothing",
             "mixin Ask { void shut(); }\n"
             "class Till with Ask implements Gone { void go() { shut(); } }",
             "Ask"),
        dart("super's", "class Till extends Low with Mix { void go() { super.shut(); } }", "Mix"),
        dart("what a mixin is `on` is no base of it, which would go before the class",
             "mixin On on Low {}\nclass Mid extends Low { void shut() {} }\n"
             "class Till extends Mid with On { void go() { shut(); } }",
             "Mid"),
        dart("the class's before an interface's",
             "class Till extends Low implements Mix { void go() { shut(); } }", "Low"),
        dart("a mixin's before a class that is not here",
             "class Till extends Gone with Mix { void go() { shut(); } }", "Mix"),
        dart("a mixin that is not here may have it",
             "class Till extends Low with Gone { void go() { shut(); } }", "Low", "candidate")));

const std::string kPhp = "<?php\nclass Low { function shut() {} function turn() {} }\n"
                         "trait Mix { function shut() {} abstract function turn(); }\n";

EdgeCase php(const char* what, const std::string& calls, const std::string& owner,
             const char* expected = "certain", const std::string& name = "shut",
             const std::string& more = {}, const std::string& base = "Low") {
    return {what,
            {{"a.php", kPhp + more + "class Till extends " + base +
                           (more.empty() ? " {\n  use Mix;" : " {") + "\n  function go() { " +
                           calls + " }\n}\n"}},
            "a.php:Till::go",
            "a.php:" + owner + "::" + name,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfPhp, BaseOrder,
    ::testing::Values(php("a trait's", "$this->shut();", "Mix"),
                      php("and not the class's above", "$this->shut();", "Low", "none"),
                      php("parent is the class", "parent::shut();", "Low"),
                      php("what a trait asks for is the class's above", "$this->turn();", "Low",
                          "certain", "turn"),
                      php("or of one that is not here", "$this->turn();", "Mix", "candidate",
                          "turn", {}, "Gone"),
                      EdgeCase{"and an interface that is not here writes nothing",
                               {{"a.php", kPhp + "interface Near extends Far {}\n"
                                                 "class Till implements Near, Gone {\n  use Mix;\n"
                                                 "  function go() { $this->turn(); }\n}\n"}},
                               "a.php:Till::go",
                               "a.php:Mix::turn",
                               "certain"},
                      php("a class above has it from its trait", "parent::shut();", "Mix",
                          "certain", "shut", "class Low2 extends Low { use Mix; }\n", "Low2")));

const std::string kJava = "interface Mix { default void shut() {} }\n"
                          "class Other { void shut() {} }\n";
const std::string kSwift = "protocol Mix {}\nextension Mix { func shut() {} }\n"
                           "class Other { func shut() {} }\n";

INSTANTIATE_TEST_SUITE_P(
    PastOneThatIsNotHere, BaseOrder,
    ::testing::Values(
        whose("Java: two interfaces with one method are an error", "a.java",
              kJava + "class Till implements Gone, Mix { void go() { shut(); } }\n", "Mix"),
        whose("Java: a class goes before an interface", "a.java",
              kJava + "class Till extends Gone implements Mix { void go() { shut(); } }\n", "Mix",
              "candidate"),
        whose("Kotlin: which of them is the class is not told", "a.kt",
              "interface Mix { fun shut() {} }\n"
              "class Till : Gone(), Mix { fun go() { shut() } }\n",
              "Mix", "candidate"),
        whose("Swift: a struct has protocols alone", "a.swift",
              kSwift + "struct Till: Gone, Mix { func go() { shut() } }\n", "Mix"),
        whose("Swift: a class has its superclass first", "a.swift",
              kSwift + "class Till: Gone, Mix { func go() { shut() } }\n", "Mix", "candidate"),
        whose("Swift: and protocols behind it", "a.swift",
              kSwift + "class Low {}\nclass Till: Low, Gone, Mix { func go() { shut() } }\n",
              "Mix")));

// A library's interface is built on nothing that is here. One that is here twice may be.
EdgeCase of_two(const char* what, const std::string& till, const char* expected) {
    return {what,
            {{"m/p/Mix.java", "package p;\npublic interface Mix { default void shut() {} }\n"},
             {"m/p/Near.java", "package p;\npublic interface Near extends Gone { }\n"},
             {"m/p/Next.java", "package p;\npublic interface Next extends Far { }\n"},
             {"a/p/Gone.java",
              "package p;\npublic interface Gone extends Mix { default void shut() {} }\n"},
             {"b/p/Gone.java", "package p;\npublic interface Gone { }\n"},
             {"m/p/Till.java",
              "package p;\npublic class Till " + till + " { void go() { shut(); } }\n"}},
            "m/p/Till.java:Till.go",
            "m/p/Mix.java:Mix.shut",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    PastOneThatIsHereTwice, BaseOrder,
    ::testing::Values(of_two("Java: it may be built on that one", "implements Gone, Mix",
                             "candidate"),
                      of_two("wherever it is written", "implements Mix, Gone", "candidate"),
                      of_two("and so what is built on it", "implements Near, Mix", "candidate"),
                      of_two("a library's is not", "implements Far, Mix", "certain"),
                      of_two("nor what is built on a library's", "implements Next, Mix", "certain"),
                      EdgeCase{"Swift: a protocol that is here twice",
                               {{"Sources/App/a.swift",
                                 "protocol Mix {}\nextension Mix { func shut() {} }\n"},
                                {"Sources/App/b.swift", "protocol Gone: Mix {}\n"},
                                {"Sources/App/c.swift", "protocol Gone {}\n"},
                                {"Sources/App/d.swift",
                                 "struct Till: Gone, Mix { func go() { shut() } }\n"}},
                               "Sources/App/d.swift:Till.go",
                               "Sources/App/a.swift:Mix.shut",
                               "candidate"}));

// What an interface has in the place of another's hides that one, whichever a class names first.
const std::string kRefined = "interface Mix { default void shut() {} default void turn() {} }\n"
                             "interface Near extends Mix { default void shut() {} }\n"
                             "interface Nearer extends Near { default void shut() {} }\n"
                             "class Low implements Mix { }\n"
                             "class Own implements Mix { public void shut() {} }\n";

EdgeCase refined(const char* what, const std::string& till, const std::string& owner,
                 const char* expected = "certain") {
    return whose(what, "a.java", kRefined + "class Till " + till + " { void go() { shut(); } }\n",
                 owner, expected);
}

INSTANTIATE_TEST_SUITE_P(
    OfAnInterfaceBuiltOnAnother, BaseOrder,
    ::testing::Values(
        refined("Java: the one that is built on the other", "implements Mix, Near", "Near"),
        refined("and not the one that is written first", "implements Mix, Near", "Mix", "none"),
        refined("the other way round", "implements Near, Mix", "Near"),
        refined("the one furthest down of three", "implements Mix, Near, Nearer", "Nearer"),
        refined("in any order", "implements Nearer, Mix, Near", "Nearer"),
        refined("before what the class above has of an interface", "extends Low implements Near",
                "Near"),
        refined("and not before what that class writes", "extends Own implements Near", "Own"),
        whose("what it does not have again is the first one's", "a.java",
              kRefined + "class Till implements Mix, Near { void go() { turn(); } }\n", "Mix",
              "none"),
        EdgeCase{
            "what it does not have again",
            {{"a.java", kRefined + "class Till implements Mix, Near { void go() { turn(); } }\n"}},
            "a.java:Till.go",
            "a.java:Mix.turn",
            "certain"},
        EdgeCase{"what takes another number of arguments",
                 {{"a.java", "interface Mix { default void shut() {} }\n"
                             "interface Near extends Mix { default void shut(int n) {} }\n"
                             "class Till implements Mix, Near { void go() { shut(); } }\n"}},
                 "a.java:Till.go",
                 "a.java:Mix.shut",
                 "certain"},
        whose("Kotlin", "a.kt",
              "interface Mix { fun shut() {} }\n"
              "interface Near : Mix { override fun shut() {} }\n"
              "class Till : Mix, Near { fun go() { shut() } }\n",
              "Near"),
        EdgeCase{"C#",
                 {{"a.cs", "interface IMix { void Shut(); }\n"
                           "interface INear : IMix { new void Shut(); }\n"
                           "interface ITill : IMix, INear { }\n"
                           "class Use { void Go(ITill t) { t.Shut(); } }\n"}},
                 "a.cs:Use.Go",
                 "a.cs:INear.Shut",
                 "certain"},
        whose("Swift", "a.swift",
              "protocol Mix {}\nextension Mix { func shut() {} }\n"
              "protocol Near: Mix {}\nextension Near { func shut() {} }\n"
              "struct Till: Mix, Near { func go() { shut() } }\n",
              "Near"),
        EdgeCase{"TypeScript takes the first",
                 {{"a.ts", "interface Mix { shut(): void }\n"
                           "interface Near extends Mix { shut(): void }\n"
                           "interface Till extends Mix, Near { }\n"
                           "function go(t: Till) { t.shut(); }\n"}},
                 "a.ts:go",
                 "a.ts:Mix.shut",
                 "certain"}));

/// Scala has a method of each list of types, those a class inherits too.
EdgeCase beside(const char* what, const std::string& own, const char* to, const char* expected) {
    return whose(what, "a.scala",
                 "class Low { def shut(n: Int): Unit = {} }\n"
                 "class Till extends Low {\n  " +
                     own + " def shut(n: String): Unit = {}\n  def go(): Unit = { shut(1) }\n}\n",
                 to, expected);
}

INSTANTIATE_TEST_SUITE_P(BesideItsOwn, BaseOrder,
                         ::testing::Values(beside("another of the base", "", "Low", "candidate"),
                                           beside("and its own", "", "Till", "candidate"),
                                           beside("one that it overrides", "override", "Till",
                                                  "certain")));

} // namespace
