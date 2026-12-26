// A container that several files open is one symbol of several places, and the same name in two
// packages is two symbols (index/reopened.hpp): both, for each language whose plugin says that
// something may be opened again.
#include "analysis/extract/rules.hpp"
#include "engine/index/queries.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <ostream>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Symbols = std::vector<std::set<std::string>>; // each as its places, "path:line"

struct Reopening {
    std::string language;
    std::string name;
    /// The file that marks a package, and what is in it.
    std::pair<std::string, std::string> package;
    Files files;
    std::set<std::string> places;
};

std::ostream& operator<<(std::ostream& out, const Reopening& c) {
    return out << c.language;
}

const std::vector<Reopening>& cases() {
    static const std::vector<Reopening> kCases{
        {"ruby",
         "Shop::Till",
         {"Gemfile", "source 'https://rubygems.org'\n"},
         {{"app/till.rb", "module Shop\n  class Till\n    def open; end\n  end\nend\n"},
          {"app/till/cash.rb", "module Shop\n  class Till\n    def count; end\n  end\nend\n"},
          {"app/bank.rb", "class Bank\n  class Till\n  end\nend\n"}},
         {"app/till.rb:2", "app/till/cash.rb:2"}},
        {"typescript",
         "Window",
         {"package.json", "{ \"name\": \"till\" }\n"},
         {{"src/till.ts",
           "export {};\ndeclare global {\n  interface Window {\n    till: string;\n  }\n}\n"},
          {"src/globals.d.ts", "interface Window {\n  bank: string;\n}\n"},
          {"src/view.ts", "export interface Window {\n  width: number;\n}\n"}},
         {"src/till.ts:3", "src/globals.d.ts:1"}},
        {"tsx",
         "Shop",
         {"package.json", "{ \"name\": \"till\" }\n"},
         {{"src/till.tsx", "namespace Shop {\n  const till = 1;\n}\n"},
          {"src/bank.tsx", "namespace Shop {\n  const bank = 1;\n}\n"},
          {"src/view.tsx", "export namespace Shop {\n  export const view = 1;\n}\n"}},
         {"src/till.tsx:1", "src/bank.tsx:1"}},
        {"cpp",
         "shop",
         {"CMakeLists.txt", "project(till)\n"},
         {{"src/till.cpp", "namespace shop {\nint till() { return 1; }\n} // namespace shop\n"},
          {"src/bank/bank.cpp",
           "namespace shop {\nint bank() { return 1; }\n} // namespace shop\n"},
          {"src/bank/CMakeLists.txt", "add_library(bank bank.cpp)\n"},
          {"src/own.cpp", "namespace {\nnamespace shop {\nint own() { return 1; }\n}\n}\n"}},
         {"src/till.cpp:1", "src/bank/bank.cpp:1"}},
        {"csharp",
         "Till",
         {"Till.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n"},
         {{"Till.cs", "namespace Shop;\npublic partial class Till { public void Open() {} }\n"},
          {"Cash/Till.cs",
           "namespace Shop;\npublic partial class Till { public void Close() {} }\n"},
          {"Bank/Till.cs", "namespace Bank;\npublic partial class Till { }\n"}},
         {"Till.cs:2", "Cash/Till.cs:2"}},
        {"kotlin",
         "Clock",
         {"build.gradle.kts", "plugins { kotlin(\"multiplatform\") }\n"},
         {{"src/commonMain/Clock.kt",
           "package shop\n\nexpect class Clock {\n  fun now(): Long\n}\n"},
          {"src/jvmMain/Clock.kt",
           "package shop\n\nactual class Clock {\n  actual fun now(): Long = 1\n}\n"},
          {"src/commonMain/bank/Clock.kt", "package bank\n\nexpect class Clock\n"}},
         {"src/commonMain/Clock.kt:3", "src/jvmMain/Clock.kt:3"}},
        {"php",
         "Shop\\Till",
         {"composer.json", "{ \"name\": \"shop/till\" }\n"},
         {{"src/Cash.php", "<?php\nnamespace Shop\\Till;\nclass Cash {}\n"},
          {"src/Bank.php", "<?php\nnamespace Shop\\Till;\nclass Bank {}\n"}},
         {"src/Cash.php:2", "src/Bank.php:2"}},
        {"scala",
         "shop.till",
         {"build.sbt", "name := \"till\"\n"},
         {{"src/Cash.scala", "package shop.till\n\nclass Cash\n"},
          {"src/Bank.scala", "package shop.till\n\nclass Bank\n"}},
         {"src/Cash.scala:1", "src/Bank.scala:1"}},
        {"proto",
         "shop.v1",
         {"buf.yaml", "version: v2\n"},
         {{"cash.proto", "syntax = \"proto3\";\npackage shop.v1;\nmessage Cash {}\n"},
          {"bank.proto", "syntax = \"proto3\";\npackage shop.v1;\nmessage Bank {}\n"}},
         {"cash.proto:2", "bank.proto:2"}},
        {"objc",
         "Till",
         {"CMakeLists.txt", "project(till)\n"},
         {{"Till.m", "#import \"Till.h\"\n@implementation Till\n- (void)open {}\n@end\n"},
          {"Till+Cash.m",
           "#import \"Till.h\"\n@implementation Till (Cash)\n- (void)count {}\n@end\n"}},
         {"Till.m:2", "Till+Cash.m:2"}}};
    return kCases;
}

class Reopened : public NameUses {
protected:
    std::set<std::string> places(const std::vector<indexer::Row>& rows) const {
        std::set<std::string> out;
        for (const auto row : rows) {
            const auto v = indexer::view(*snap_, snap_->row_node(row));
            out.insert(v.path + ":" + std::to_string(v.line));
        }
        return out;
    }

    /// The symbols a name has, those of one place too.
    Symbols symbols(const std::string& spec) const {
        Symbols out;
        for (const auto& symbol : indexer::named_symbols(*snap_, spec)) {
            out.push_back(places(symbol));
        }
        std::ranges::sort(out);
        return out;
    }

    /// The places the one symbol that is meant has; empty when that is for the asker to say.
    std::set<std::string> meant(const std::string& spec) const {
        return places(indexer::places_of(*snap_, indexer::meant_symbol(*snap_, spec).rows));
    }
};

class ReopenedIn : public Reopened, public ::testing::WithParamInterface<Reopening> {};

TEST_P(ReopenedIn, OnePackageIsOneSymbolOfAllItsPlaces) {
    const auto& c = GetParam();
    auto files = c.files;
    files.push_back(c.package);
    load(files);
    EXPECT_TRUE(std::ranges::count(symbols(c.name), c.places) == 1)
        << ::testing::PrintToString(symbols(c.name));
}

TEST_P(ReopenedIn, TwoPackagesAreTwoSymbols) {
    const auto& c = GetParam();
    Files files;
    Symbols expected;
    for (const std::string root : {"packages/a/", "packages/b/"}) {
        files.emplace_back(root + c.package.first, c.package.second);
        for (const auto& [path, text] : c.files) {
            files.emplace_back(root + path, text);
        }
        auto& places = expected.emplace_back();
        for (const auto& place : c.places) {
            places.insert(root + place);
        }
    }
    load(files);
    const auto found = symbols(c.name);
    for (const auto& one : expected) {
        EXPECT_EQ(std::ranges::count(found, one), 1) << ::testing::PrintToString(found);
    }
    EXPECT_TRUE(indexer::meant_symbol(*snap_, c.name).rows.empty())
        << "which of the two is for the asker to say";
}

INSTANTIATE_TEST_SUITE_P(Languages, ReopenedIn, ::testing::ValuesIn(cases()),
                         [](const auto& param) { return param.param.language; });

TEST_F(Reopened, EachLanguageThatSaysSoHasACase) {
    load({{"a.rb", "x = 1\n"}});
    std::set<std::string> declared;
    for (const auto& language : snap_->languages().languages()) {
        const auto& rules = language->rules();
        const bool partial = std::ranges::any_of(rules.keywords, [](const auto& keyword) {
            return (keyword.modifiers & analysis::extract::modifier::partial) != 0;
        });
        if (partial || !rules.reopened.kinds.empty()) {
            declared.emplace(language->id());
        }
    }
    std::set<std::string> tested;
    for (const auto& c : cases()) {
        tested.insert(c.language);
    }
    EXPECT_EQ(tested, declared);
}

// Two scripts of one repository, which nothing loads together.
TEST_F(Reopened, TwoClassesThatDefineOneMethodAreTwo) {
    load({{"bin/a.rb", "class Runner\n  def run; end\nend\n"},
          {"bin/b.rb", "class Runner\n  def run; end\nend\n"}});
    EXPECT_EQ(symbols("Runner"), (Symbols{{"bin/a.rb:1"}, {"bin/b.rb:1"}}));
}

TEST_F(Reopened, AClassMethodAndAnInstanceMethodOfOneNameAreNoTwoRuns) {
    load({{"app/a.rb", "class Runner\n  def self.run; end\nend\n"},
          {"app/b.rb", "class Runner\n  def run; end\nend\n"}});
    EXPECT_EQ(meant("Runner"), (std::set<std::string>{"app/a.rb:1", "app/b.rb:1"}));
}

TEST_F(Reopened, TwoClassesOverTwoBasesAreTwo) {
    load({{"examples/a.rb", "class App < Roda\nend\n"},
          {"examples/b.rb", "class App < Sinatra::Base\nend\n"},
          {"app/c.rb", "class Till < Base\nend\n"},
          {"app/d.rb", "class Till\n  include Cash\nend\n"},
          {"app/e.rb", "class Till < Base\nend\n"}});
    EXPECT_EQ(symbols("App"), (Symbols{{"examples/a.rb:1"}, {"examples/b.rb:1"}}));
    EXPECT_EQ(meant("Till"), (std::set<std::string>{"app/c.rb:1", "app/d.rb:1", "app/e.rb:1"}));
}

// To Ruby the test's class is the program's opened again. To who asks it is where the program
// never goes, once it replaces what the program defines.
TEST_F(Reopened, ATestsFakeIsNoPlaceOfTheClassItReplaces) {
    load({{"app/till.rb", "class Till\n  def open; end\nend\n"},
          {"app/till/cash.rb", "class Till\n  def count; end\nend\n"},
          {"spec/fakes.rb", "class Till\n  def open; end\nend\n"}});
    EXPECT_EQ(meant("Till"), (std::set<std::string>{"app/till.rb:1", "app/till/cash.rb:1"}));
    EXPECT_EQ(indexer::meant_symbol(*snap_, "Till").others.size(), 1U);
}

TEST_F(Reopened, ATestThatOpensTheProgramsModuleComesLast) {
    load({{"app/z.rb", "module Shop\n  class Till; end\nend\n"},
          {"spec/a_spec.rb", "module Shop\n  class TillTest; end\nend\n"}});
    const auto rows = indexer::meant_symbol(*snap_, "Shop").rows;
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_EQ(snap_->symbols().path(rows.front()), "app/z.rb");
}

TEST_F(Reopened, APartThatDoesNotSaySoIsAnother) {
    load({{"a.cs", "namespace Shop;\npublic partial class Till { }\n"},
          {"b.cs", "namespace Shop;\npublic class Till { }\n"}});
    EXPECT_EQ(symbols("Till").size(), 2U);
}

TEST_F(Reopened, AClassAndAModuleOfOneNameAreTwo) {
    load({{"a.rb", "class Shop\nend\n"}, {"b.rb", "module Shop\nend\n"}});
    EXPECT_EQ(symbols("Shop").size(), 2U);
}

TEST_F(Reopened, AnExampleInADocumentIsNoPlace) {
    load({{"a.md", "# A\n\n```ruby\nclass Shop\nend\n```\n"},
          {"b.md", "# B\n\n```ruby\nclass Shop\nend\n```\n"}});
    EXPECT_EQ(symbols("Shop").size(), 2U);
}

// What writes changes that one, and what asks who uses the module asks of it all.
TEST_F(Reopened, AHandleOrAPathNamesOnePlaceOfTheWhole) {
    load({{"app/a.rb", "module Shop\nend\n"}, {"app/b.rb", "module Shop\nend\n"}});
    ASSERT_EQ(meant("Shop").size(), 2U);
    for (const auto row : indexer::resolve_symbol(*snap_, "Shop")) {
        const std::string path(snap_->symbols().path(row));
        for (const auto& spec : {indexer::symbol_handle(*snap_, row), path + ":Shop"}) {
            EXPECT_EQ(symbols(spec), Symbols{places({row})});
            const auto found = indexer::meant_symbol(*snap_, spec);
            EXPECT_EQ(found.named, 1U);
            EXPECT_EQ(found.rows.size(), 2U);
            EXPECT_EQ(found.rows.front(), row);
        }
    }
}

// What encloses it all is one more package, and what is under it are not its.
TEST_F(Reopened, APackageInsideAnotherIsItsOwn) {
    load({{"Gemfile", ""},
          {"app/a.rb", "module Shop\nend\n"},
          {"lib/b.rb", "module Shop\nend\n"},
          {"engines/till/till.gemspec", "Gem::Specification.new\n"},
          {"engines/till/lib/c.rb", "module Shop\nend\n"}});
    EXPECT_EQ(symbols("Shop"),
              (Symbols{{"app/a.rb:1", "lib/b.rb:1"}, {"engines/till/lib/c.rb:1"}}));
}

} // namespace
} // namespace ulsp::test
