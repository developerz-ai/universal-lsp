// What a name means in Scala: by the package a file is in and what it imports, never by a
// class called the same elsewhere. Each case stands for a place in apache/spark.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;
using Lines = std::vector<std::string>;

/// The edges out of the file `from` that are of code, as `Use.run -calls[resolved]-> a.scala:f`.
Lines out_of(const Files& files, const std::string& from) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    Lines out;
    for (const auto& e : g.dump_edges()) {
        if (e.starts_with(from) && e.find("-contains[") == std::string::npos) {
            const auto rest = e.substr(from.size());
            out.push_back(rest.starts_with(':') ? rest.substr(1) : rest);
        }
    }
    return out;
}

// deploy/master/ui/LogPage.scala imports Utils.getLog; the worker's LogPage has a private one.
TEST(ResolveScala, AnImportedFunctionIsNoMemberOfAClassOfTheSameName) {
    const Files files{
        {"Sums.scala", "package shop\nobject Sums { def total(n: Int): Int = n }\n"},
        {"a/Page.scala", "package shop.a\nclass Page {\n  def render(): Int = total(1)\n"
                         "  private def total(n: Int): Int = n\n}\n"},
        {"b/Page.scala", "package shop.b\nimport shop.Sums.total\n"
                         "class Page { def render(): Int = total(2) }\n"},
        {"c/Page.scala", "package shop.c\nclass Page extends Lib { def render() = total(2) }\n"}};
    EXPECT_EQ(out_of(files, "a/Page.scala"),
              Lines{"Page.render -calls[resolved]-> a/Page.scala:Page.total"});
    EXPECT_EQ(out_of(files, "b/Page.scala"),
              (Lines{" -imports[resolved]-> Sums.scala",
                     "Page.render -calls[resolved]-> Sums.scala:Sums.total"}));
    EXPECT_EQ(out_of(files, "c/Page.scala"), Lines{});
}

// A class without its base has none of what that gives, and nothing says that one is missing.
TEST(ResolveScala, ABaseMayStandBehindItsPackage) {
    const Files files{{"shop/Till.scala", "package shop\nclass Till\nclass Rack[T]\n"},
                      {"mall/Desk.scala", "package mall\nclass Desk extends shop.Till\n"
                                          "class Shelf extends shop.Rack[Int]\n"}};
    const auto edges = out_of(files, "mall/Desk.scala");
    const auto extends = [&](const std::string& from, const std::string& to) {
        return std::ranges::any_of(edges, [&](const std::string& edge) {
            return edge.starts_with(from + " -extends") &&
                   edge.ends_with("-> shop/Till.scala:" + to);
        });
    };
    EXPECT_TRUE(extends("Desk", "Till")) << ::testing::PrintToString(edges);
    EXPECT_TRUE(extends("Shelf", "Rack")) << ::testing::PrintToString(edges);
}

// connect/shims has a second SparkConf, in another package.
TEST(ResolveScala, AnImportSaysWhichOfTwoClassesOfAName) {
    const std::string body = "class Use { val conf = new Conf() }\n";
    const Files files{
        {"core/src/main/scala/shop/Conf.scala",
         "package shop\nclass Conf(strict: Boolean)\nprivate[shop] object Conf { val size = 1 }\n"},
        {"shims/src/main/scala/shims.scala", "package shop.shims\nclass Conf\n"},
        {"sql/src/main/scala/shop/sql/Named.scala", "package shop.sql\nimport shop.Conf\n" + body},
        {"sql/src/main/scala/shop/sql/Listed.scala",
         "package shop.sql\nimport shop.{Conf, Rdd}\n" + body},
        {"sql/src/main/scala/shop/sql/Starred.scala", "package shop.sql\nimport shop._\n" + body},
        {"sql/src/main/scala/shop/Beside.scala", "package shop\n" + body},
        {"sql/src/main/scala/shop/sql/Renamed.scala",
         "package shop.sql\nimport shop.{Conf => Settings}\n"
         "class Use { val conf = new Settings() }\n"}};
    const std::string wanted =
        "Use.conf -instantiates[resolved]-> core/src/main/scala/shop/Conf.scala:Conf";
    for (const auto* name : {"shop/sql/Named", "shop/sql/Listed", "shop/sql/Starred", "shop/Beside",
                             "shop/sql/Renamed"}) {
        SCOPED_TRACE(name);
        const auto edges = out_of(files, "sql/src/main/scala/" + std::string(name) + ".scala");
        ASSERT_FALSE(edges.empty());
        EXPECT_EQ(edges.back(), wanted);
    }
}

// `import shop._` in a module that has files of the package too: what they lack, another module's
// may have, and the nearest that has the name is meant.
TEST(ResolveScala, AnImportOfAPackageReachesItsOtherModules) {
    Files files{{"core/src/main/scala/shop/Till.scala", "package shop\nclass Till(n: Int)\n"},
                {"sql/src/main/scala/shop/Beside.scala", "package shop\nclass Beside\n"},
                {"sql/src/main/scala/shop/sql/Use.scala",
                 "package shop.sql\nimport shop._\nclass Use { val till = new Till(1) }\n"}};
    const auto last = [&] { return out_of(files, "sql/src/main/scala/shop/sql/Use.scala").back(); };
    const std::string head = "Use.till -instantiates[resolved]-> ";
    EXPECT_EQ(last(), head + "core/src/main/scala/shop/Till.scala:Till");
    files["sql/src/main/scala/shop/Beside.scala"] += "class Till(n: Int)\n";
    EXPECT_EQ(last(), head + "sql/src/main/scala/shop/Beside.scala:Till");
}

TEST(ResolveScala, AnImportOfACompanionGivesItsMembers) {
    const Files files{
        {"a.scala", "package shop\nclass Till {\n  import Till._\n  def run(): Int = open(1)\n}\n"
                    "object Till { def open(n: Int): Int = n }\n"},
        {"b.scala", "package shop\nimport Till.open\nclass Use { def run(): Int = open(1) }\n"}};
    EXPECT_EQ(out_of(files, "a.scala"), Lines{"Till.run -calls[resolved]-> a.scala:Till.open"});
    EXPECT_EQ(out_of(files, "b.scala"), (Lines{" -imports[resolved]-> a.scala",
                                               "Use.run -calls[resolved]-> a.scala:Till.open"}));
}

// What a use does not mean of the two leaves the other as sure as it is alone: found by its name
// only, in the package above, or in a file of no package in another directory.
TEST(ResolveScala, ACompanionLeftOutMakesTheOtherNoSurer) {
    const std::string use = "class Use { def run() = new Till(1) }\n";
    const std::string till = "class Till(n: Int)\n";
    const std::string object = "object Till { val size = 1 }\n";
    const auto uses = [&](const std::string& package, const std::string& beside,
                          const std::string& below) {
        const auto edges =
            out_of({{"a/till.scala", (package.empty() ? "" : "package shop\n") + till + beside},
                    {"b/till.scala", below},
                    {"c/use.scala", package + use}},
                   "c/use.scala");
        return edges.size() == 1 ? edges.front() : std::to_string(edges.size()) + " edges";
    };
    const std::string in = "package shop.front.desk\n";
    const auto guess = uses(in, "", "");
    EXPECT_EQ(guess, "Use.run -instantiates_candidate[heuristic of 1]-> a/till.scala:Till");
    EXPECT_EQ(uses(in, object, ""), guess);
    EXPECT_EQ(uses(in, "", "package shop.front\n" + object), guess) << "of another package";
    const auto unique = uses("", "", "");
    EXPECT_EQ(unique, "Use.run -instantiates[name_unique]-> a/till.scala:Till");
    EXPECT_EQ(uses("", object, ""), unique);
}

// An import in a body holds from there to the end of the body.
TEST(ResolveScala, AnImportHoldsWhereItIsWritten) {
    const Files files{{"a.scala", "package lib\nobject Sums { def total(n: Int): Int = n }\n"},
                      {"b.scala", "package shop\nclass Use {\n"
                                  "  def one(): Int = { import lib.Sums.total; total(1) }\n"
                                  "  def two(): Int = total(2)\n}\n"}};
    EXPECT_EQ(out_of(files, "b.scala"), (Lines{" -imports[resolved]-> a.scala",
                                               "Use.one -calls[resolved]-> a.scala:Sums.total"}));
}

// ml/param/params.scala: a class whose only other constructor calls that of its head.
TEST(ResolveScala, ThisCallsAnotherConstructor) {
    EXPECT_EQ(out_of({{"a.scala", "class Param(val name: String, val low: Int) {\n"
                                  "  def this(name: String) = this(name, 0)\n}\n"}},
                     "a.scala"),
              Lines{"Param.this -calls[resolved]-> a.scala:Param"});
    const auto three =
        out_of({{"a.scala", "class Param(name: String, doc: String, low: Int) {\n"
                            "  def this(name: String, doc: String) = this(name, doc, 0)\n"
                            "  def this(name: String) = this(name, \"\")\n}\n"
                            "class Plain {\n  def this(name: String) = { this(); run() }\n"
                            "  def run(): Unit = {}\n}\n"}},
               "a.scala");
    EXPECT_EQ(three, (Lines{"Param.this -calls[resolved]-> a.scala:Param",
                            "Param.this -calls[resolved]-> a.scala:Param.this",
                            "Plain.this -calls[resolved]-> a.scala:Plain",
                            "Plain.this -calls[resolved]-> a.scala:Plain.run"}));
}

// catalyst's InMemoryCatalog has a field `functions`, WholeStageCodegenExec a pattern variable;
// `object functions` is what most of sql's users call through.
TEST(ResolveScala, AVariableIsNoObjectOfItsName) {
    const Files files{
        {"functions.scala", "package shop\nobject functions { def pick(a: Int): Int = a }\n"},
        {"Use.scala",
         "package shop\nclass Catalog {\n  protected val functions = load()\n"
         "  def own(n: Int) = functions.pick(n)\n}\n"
         "class Low extends Catalog { def inherited(n: Int) = functions.pick(n) }\n"
         "class Plan(all: Rows) {\n"
         "  def pattern() = all.map { case (i, functions) if functions.pick(1) => i }\n"
         "  def parameter(functions: Rows) = functions.pick(1)\n"
         "  def closure() = all.map { functions => functions.pick(1) }\n"
         "  def held() = { val functions = all; functions.pick(1) }\n"
         "  def loop() = for (functions <- all) yield functions.pick(1)\n"
         "  def meant() = functions.pick(1)\n}\n"}};
    const auto edges = out_of(files, "Use.scala");
    for (const auto& edge : edges) {
        const bool certain = edge.find("-calls[") != std::string::npos;
        EXPECT_EQ(certain, edge.starts_with("Plan.meant ")) << edge;
    }
    EXPECT_EQ(
        std::ranges::count(edges, "Plan.meant -calls[resolved]-> functions.scala:functions.pick"),
        1);
}

// `def run(f: Int => Int) = f(1)` calls its parameter, no method `f` of the class.
TEST(ResolveScala, ABareCallOfAVariableIsNoMethod) {
    EXPECT_EQ(out_of({{"a.scala", "class Use {\n  def f(n: Int): Int = n\n"
                                  "  def run(f: Int => Int): Int = f(1)\n"
                                  "  def own(): Int = f(1)\n"
                                  "  def nested(): Int = { def f(n: Int) = n; f(1) }\n}\n"}},
                     "a.scala"),
              Lines{"Use.own -calls[resolved]-> a.scala:Use.f"});
}

} // namespace
