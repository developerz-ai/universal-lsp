// Which constant a Ruby name in a class means (ruby_constants.cpp): the
// nesting around it, then the ancestors the workspace shows, then the top
// level. An ancestor outside the workspace is assumed to hold no constant.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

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

void expect_none(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

const std::string kItems = "class Item\n  def get\n  end\nend\n"
                           "module M\n  class Item\n    def put\n    end\n  end\nend\n";

// Ruby asks a class's ancestors before the top level.
TEST(RubyConstants, AnIncludedModulesConstantComesBeforeTheTopLevels) {
    const auto found =
        edges({{"items.rb", kItems},
               {"c.rb", "class C\n  include M\n  def f\n    Item.new.put\n  end\nend\n"}});
    expect(found, "c.rb:C::f -instantiates[resolved]-> items.rb:M::Item");
    expect(found, "c.rb:C::f -calls[resolved]-> items.rb:M::Item::put");
    expect_none(found, "-> items.rb:Item");
}

TEST(RubyConstants, ASuperclassesConstantComesBeforeTheTopLevels) {
    const auto found =
        edges({{"items.rb", kItems},
               {"base.rb", "class Base\n  class Item\n    def put\n    end\n  end\nend\n"},
               {"c.rb", "class C < Base\n  def f\n    Item.new.put\n  end\nend\n"}});
    expect(found, "c.rb:C::f -instantiates[resolved]-> base.rb:Base::Item");
    expect(found, "c.rb:C::f -calls[resolved]-> base.rb:Base::Item::put");
}

const std::string kShopIn = "  module Shop\n    class Repo\n      def find\n      end\n    end\n"
                            "  end\nend\n";
const std::string kTopShop = "module Shop\n  class Repo\n    def find\n    end\n  end\nend\n";

// An `include` that is a statement of the class body runs; one anywhere else
// in the body (an arm, a loop, a block, a rescue) may not: with it
// `Shop::Repo` is B's, without it the top level's. Both answers, neither certain.
TEST(RubyConstants, AnIncludeNotAStatementOfTheBodyLeavesBothAnswers) {
    for (const std::string include :
         {"  include B if ENV['X']\n", "  if ENV['X']\n    include B\n  end\n",
          "  if ENV['X']\n  else\n    include B\n  end\n",
          "  if ENV['X']\n  elsif ENV['Y']\n    include B\n  end\n",
          "  unless ENV['X']\n    include B\n  end\n",
          "  unless ENV['X']\n  else\n    include B\n  end\n",
          "  case ENV['X']\n  when 'a' then include B\n  end\n",
          "  case ENV['X']\n  when 'a'\n    include B\n  end\n",
          "  case ENV['X']\n  when 'a'\n  else\n    include B\n  end\n",
          "  begin\n    x\n  rescue\n    include B\n  end\n",
          "  while ENV['X']\n    include B\n  end\n", "  [1].each { include B }\n",
          "  [1].each do\n    include B\n  end\n"}) {
        SCOPED_TRACE(include);
        const auto found = edges(
            {{"shop.rb", kTopShop},
             {"b.rb", "module B\n" + kShopIn},
             {"c.rb", "class C\n" + include + "  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
        expect(found, "c.rb:C::f -calls_candidate[heuristic of 2]-> b.rb:B::Shop::Repo::find");
        expect(found, "c.rb:C::f -calls_candidate[heuristic of 2]-> shop.rb:Shop::Repo::find");
        expect_none(found, "c.rb:C::f -calls[resolved]");
        expect_none(found, "c.rb:C::f -instantiates[resolved]");
    }
}

// An anonymous class made in the class body (`Class.new { ... }`) is a class
// of its own: an `include` anywhere in its block, guarded or not, is no base
// of the class around it.
TEST(RubyConstants, AnAnonymousClassesIncludeIsNoBaseOfTheClassAroundIt) {
    for (const std::string made :
         {"  Class.new { include B if ENV['X'] }\n",
          "  Class.new do\n    include B if ENV['X']\n  end\n",
          "  Module.new do\n    if ENV['X']\n      include B\n    end\n  end\n",
          "  Struct.new(:a) do\n    [1].each do\n      include B if ENV['X']\n    end\n  end\n",
          "  Data.define(:a) { include B if ENV['X'] }\n",
          "  ::Class.new { include B if ENV['X'] }\n", "  ::Class.new { include B }\n",
          "  ::Data.define(:a) { include B if ENV['X'] }\n", "  Class.new { include B }\n"}) {
        SCOPED_TRACE(made);
        const auto found = edges(
            {{"shop.rb", kTopShop},
             {"b.rb", "module B\n" + kShopIn},
             {"c.rb", "class C\n" + made + "  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
        expect(found, "c.rb:C::f -calls[resolved]-> shop.rb:Shop::Repo::find");
        expect_none(found, "-> b.rb:B::Shop::Repo");
    }
}

// Only a call that makes a class (Class.new, Module.new, Struct.new,
// Data.define) has a block of its own class: `Class.tap { ... }` runs in the
// class around it, so a guarded `include` there is that class's.
TEST(RubyConstants, AnotherCallOnClassMakesNoAnonymousClass) {
    for (const std::string block : {"  Class.tap { include B if ENV['X'] }\n",
                                    "  Struct.then do\n    include B if ENV['X']\n  end\n"}) {
        SCOPED_TRACE(block);
        const auto found = edges(
            {{"shop.rb", kTopShop},
             {"b.rb", "module B\n" + kShopIn},
             {"c.rb", "class C\n" + block + "  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
        expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> b.rb:B::Shop::Repo");
        expect_none(found, "c.rb:C::f -calls[resolved]");
    }
}

// `x.instance_eval { ... }` and its kin run the block with `self` = x: an
// `include` there is x's, never the class around it.
TEST(RubyConstants, AnEvalBlocksIncludeIsNoBaseOfTheClassAroundIt) {
    // The parenthesized one is `Struct` between two comments, not `self`: a
    // comment block ends at its own `=end` and never takes in code.
    for (const std::string on : {"Struct", "(self\n=begin\na\n=end\nStruct\n=begin\nb\n=end\n)"}) {
        for (const std::string eval : {"instance_eval", "class_eval", "module_eval", "class_exec",
                                       "module_exec", "instance_exec"}) {
            for (const std::string include : {"include B", "include B if ENV['X']"}) {
                const auto block = "  " + on + "." + eval + " { " + include + " }\n";
                SCOPED_TRACE(block);
                const auto found =
                    edges({{"shop.rb", kTopShop},
                           {"b.rb", "module B\n" + kShopIn},
                           {"c.rb", "class C\n" + block +
                                        "  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
                expect(found, "c.rb:C::f -calls[resolved]-> shop.rb:Shop::Repo::find");
                expect_none(found, "-> b.rb:B::Shop::Repo");
            }
        }
    }
}

// On `self` the block runs in the class around it: its guarded `include` is
// that class's, as when written bare.
TEST(RubyConstants, AnEvalBlockOnSelfKeepsItsIncludeInTheClass) {
    for (const std::string eval :
         {"self.class_eval", "self.instance_eval", "(self).class_eval", "( self ).instance_eval",
          "(self # the class\n  ).class_eval", "( # it\n  self).class_eval",
          "(\n=begin\nnote\n=end\nself\n  ).class_eval",
          "(\n=begin\n=ending\n=end\nself\n).class_eval"}) {
        const auto block = "  " + eval + " { include B if ENV['X'] }\n";
        SCOPED_TRACE(block);
        const auto found = edges(
            {{"shop.rb", kTopShop},
             {"b.rb", "module B\n" + kShopIn},
             {"c.rb", "class C\n" + block + "  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
        expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> b.rb:B::Shop::Repo");
        expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> shop.rb:Shop::Repo");
        expect_none(found, "c.rb:C::f -calls[resolved]");
    }
}

// Every mix of Ruby's two comment forms around a parenthesized receiver: it is
// `self` only when nothing but comments and spaces surround `self`.
TEST(RubyConstants, CommentsAroundAParenthesizedReceiverNeverChangeWhatItIs) {
    const std::vector<std::string> gaps{"",
                                        " ",
                                        "\n",
                                        " # c\n",
                                        "\n=begin\n=end\n",
                                        "\n=begin x\n=ending\n=end y\n",
                                        "\n=begin\n=end\n# c\n=begin\tz\n=end\n"};
    const auto run = [](const std::string& on) {
        const auto block = "  " + on + ".class_eval { include B if ENV['X'] }\n";
        SCOPED_TRACE(block);
        return edges(
            {{"shop.rb", kTopShop},
             {"b.rb", "module B\n" + kShopIn},
             {"c.rb", "class C\n" + block + "  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    };
    for (const auto& before : gaps) {
        for (const auto& after : gaps) {
            const auto self = run("(" + before + "self" + after + "\n)");
            expect(self, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> b.rb:B::Shop::Repo");
            const auto other = run("(" + before + "self\n" + after + "Struct" + before + "\n)");
            expect(other, "c.rb:C::f -calls[resolved]-> shop.rb:Shop::Repo::find");
            expect_none(other, "-> b.rb:B::Shop::Repo");
        }
    }
}

// A guarded `include` in a module the class includes: the class has its
// constant only if it ran; without it, the superclass's answers.
TEST(RubyConstants, AGuardedIncludeInAMixinKeepsTheSuperclassesAnswer) {
    const auto found = edges(
        {{"shop.rb", kTopShop},
         {"n.rb", "module N\n" + kShopIn},
         {"m.rb", "module M\n  include N if ENV['X']\nend\n"},
         {"base.rb", "class Base\n" + kShopIn},
         {"c.rb", "class C < Base\n  include M\n  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> n.rb:N::Shop::Repo");
    expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> base.rb:Base::Shop::Repo");
    expect_none(found, "-> shop.rb:Shop::Repo\n");
    expect_none(found, "c.rb:C::f -calls[resolved]");
}

// With the superclass's answer behind a guarded include, the top level's is
// none: the superclass always has it.
TEST(RubyConstants, AGuardedIncludeKeepsTheSuperclassesAnswer) {
    const auto found = edges(
        {{"items.rb", kItems},
         {"base.rb", "class Base\n  class Item\n  end\nend\n"},
         {"c.rb", "class C < Base\n  include M if ENV['X']\n  def f\n    Item.new\n  end\nend\n"}});
    expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> items.rb:M::Item");
    expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> base.rb:Base::Item");
    expect_none(found, "-> items.rb:Item\n");
}

// An `include` in a method of the class runs on its instance's singleton, if
// ever: no base of the class.
TEST(RubyConstants, AnIncludeInAMethodIsNoBaseOfTheClass) {
    const std::string b = "module B\n  module Shop\n    class Repo\n      def find\n      end\n"
                          "    end\n  end\nend\n";
    const auto found =
        edges({{"shop.rb", "module Shop\n  class Repo\n    def find\n    end\n  end\nend\n"},
               {"b.rb", b},
               {"c.rb", "class C\n  def setup\n    include B\n  end\n"
                        "  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    expect(found, "c.rb:C::f -calls[resolved]-> shop.rb:Shop::Repo::find");
}

const std::string kShop = "module Shop\n  class Repo\n    def find\n    end\n  end\nend\n";

// A gem's class (Minitest::Test, ActiveRecord::Base) is not in the workspace:
// assumed to hold no constant, so the top level's answers. A stated
// assumption, as the standard macros are in Rust.
TEST(RubyConstants, AnAncestorOutsideTheWorkspaceIsAssumedToHoldNoConstant) {
    const auto found = edges(
        {{"shop.rb", kShop},
         {"t.rb", "class T < Minitest::Test\n  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    expect(found, "t.rb:T::f -instantiates[resolved]-> shop.rb:Shop::Repo");
    expect(found, "t.rb:T::f -calls[resolved]-> shop.rb:Shop::Repo::find");
}

// But a base the workspace has two classes of the name for may be either,
// and either may hold the constant.
TEST(RubyConstants, AnAncestorTheWorkspaceCannotPinDownMayHoldIt) {
    const auto found =
        edges({{"shop.rb", kShop},
               {"a.rb", "module A\n  class Base\n" + kShopIn + "end\n"},
               {"b.rb", "module B\n  class Base\n  end\nend\n"},
               {"c.rb", "class C < Base\n  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    expect_none(found, "c.rb:C::f -calls[resolved]");
}

// Where neither holds it, nor what they are built on, it does not matter which of them the
// base is: the top level's. `Minitest::Test` is one of these in a repository that opens the
// class in two places, and no unit test of it led to what it tests.
TEST(RubyConstants, OfTwoAncestorsWithoutTheNameItIsTheTopLevels) {
    Files files{
        {"shop.rb", kShop},
        {"a.rb", "module Kit\n  class Test < Runnable\n  end\nend\n"},
        {"b.rb", "module Kit\n  class Test < Later\n  end\nend\n"},
        {"run.rb",
         "module Kit\n  class Runnable\n    include Asserts\n    include Loose\n  end\nend\n"},
        {"asserts.rb", "module Kit\n  module Asserts\n  end\nend\n"},
        {"deep.rb", "module Kit\n  class Deep\n" + kShopIn + "end\n"},
        {"own.rb", "module Own\n  Test = Other::Base\n  Asserts = Other\n  Loose = Other\n"
                   "  class Later\n  end\nend\n"}, // not Kit's
        {"t.rb", "class T < Kit::Test\n  def f\n    Shop::Repo.new.find\n  end\nend\n"}};
    auto found = edges(files);
    expect(found, "t.rb:T::f -instantiates[resolved]-> shop.rb:Shop::Repo");
    expect(found, "t.rb:T::f -calls[resolved]-> shop.rb:Shop::Repo::find");

    // Any of these may hold it for all that the workspace shows.
    const std::map<std::string, Files> holders{
        {"what one is built on",
         {{"run.rb", "module Kit\n  class Runnable\n" + kShopIn + "end\n"}}},
        {"what one is built on, by a class nothing had",
         {{"late.rb", "class Kit::Later < Kit::Deep\nend\n"}}},
        {"what is mixed into one from outside",
         {{"mine.rb", "module Mine\n" + kShopIn + "end\nKit::Test.include Mine\n"}}},
        {"a constant of that name", {{"kit.rb", "module Kit\n  Test = Other::Base\nend\n"}}},
        {"a constant of a bare base's name, around it",
         {{"kit.rb", "module Kit\n  Loose = Other\nend\n"}}},
        {"a constant of a bare base's name, at the top", {{"kit.rb", "Loose = Other\n"}}},
        {"a constant of a bare base's name, inherited",
         {{"up.rb", "module Kit\n  module Asserts\n    Loose = Other\n  end\nend\n"}}},
    };
    for (const auto& [what, more] : holders) {
        SCOPED_TRACE(what);
        auto all = files;
        // Written after the test was resolved, it is seen as if it had always been there.
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        for (const auto& [path, text] : more) {
            all[path] = text;
            test::feed(g, path, text);
        }
        g.settle();
        found = edges(all);
        expect_none(found, "t.rb:T::f -instantiates[resolved]");
        expect_none(found, "t.rb:T::f -calls[resolved]");
        EXPECT_EQ(test::reference_edges(g), found);
    }
}

// A base called as hundreds of classes are: too many to look at, so nothing is certain.
TEST(RubyConstants, OfVeryManyAncestorsNothingIsCertain) {
    for (const int bases : {100, 300}) {
        SCOPED_TRACE(bases);
        Files files{{"shop.rb", kShop},
                    {"c.rb", "class C < Base\n  def f\n    Shop::Repo.new\n  end\nend\n"}};
        for (int i = 0; i < bases; ++i) {
            const auto n = std::to_string(i);
            files["b" + n + ".rb"] = "module M" + n + "\n  class Base\n  end\nend\n";
        }
        const auto found = edges(files);
        const std::string line = "c.rb:C::f -instantiates[resolved]-> shop.rb:Shop::Repo";
        bases == 100 ? expect(found, line) : expect_none(found, line);
    }
}

// Ruby's ancestors are in order: a module the class includes stands before
// its superclass, whichever holds the name too.
TEST(RubyConstants, AnIncludedModuleStandsBeforeTheSuperclass) {
    const auto found =
        edges({{"items.rb", kItems},
               {"base.rb", "class Base\n  class Item\n    def put\n    end\n  end\nend\n"},
               {"c.rb", "class C < Base\n  include M\n  def f\n    Item.new.put\n  end\nend\n"}});
    expect(found, "c.rb:C::f -instantiates[resolved]-> items.rb:M::Item");
    expect(found, "c.rb:C::f -calls[resolved]-> items.rb:M::Item::put");
}

// `Base::Item` declared where Base is reopened in another file: whether it is
// there yet when the method runs depends on which file loads first.
TEST(RubyConstants, AnAncestorReopenedElsewhereWithTheNameIsNoCertainAnswer) {
    const auto found = edges({{"items.rb", kItems},
                              {"base.rb", "class Base\nend\n"},
                              {"more.rb", "class Base\n  class Item\n  end\nend\n"},
                              {"c.rb", "class C < Base\n  def f\n    Item.new\n  end\nend\n"}});
    expect_none(found, "c.rb:C::f -instantiates[resolved]");
}

// The first segment of a path is looked up the same way.
TEST(RubyConstants, APathStartsAtAnAncestorsConstant) {
    const auto found =
        edges({{"shop.rb", "module Shop\n  class Repo\n    def find\n    end\n  end\nend\n"},
               {"base.rb", "class Base\n  module Shop\n    class Repo\n      def find\n      end\n"
                           "    end\n  end\nend\n"},
               {"c.rb", "class C < Base\n  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    expect(found, "c.rb:C::f -calls[resolved]-> base.rb:Base::Shop::Repo::find");
    expect_none(found, "-> shop.rb:Shop::Repo::find");
}

// A path's first constant through a guarded include: the module's and the
// top level's, neither certain.
TEST(RubyConstants, AGuardedIncludeLeavesBothPaths) {
    const auto found = edges(
        {{"shop.rb", kShop},
         {"b.rb", "module B\n  module Shop\n    class Repo\n      def find\n      end\n    end\n"
                  "  end\nend\n"},
         {"c.rb",
          "class C\n  include B if ENV['X']\n  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> b.rb:B::Shop::Repo");
    expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> shop.rb:Shop::Repo");
    expect_none(found, "c.rb:C::f -calls[resolved]");
}

// Whether a class has a base that may hold a constant is asked once per
// class, not once per reference in it.
TEST(RubyConstants, AClassesBasesAreWeighedOncePerClass) {
    const auto examined = [](int references) {
        std::string c = "class C\n";
        for (int i = 0; i < 64; ++i) {
            c += "  include Gem" + std::to_string(i) + "\n";
        }
        c += "  def f\n";
        for (int i = 0; i < references; ++i) {
            c += "    Shop::Repo.new\n";
        }
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"shop.rb", kShop}, {"c.rb", c + "  end\nend\n"}});
        return g.resolver().stats().candidates_examined;
    };
    // 200 more references, each a few lookups: not 64 bases each.
    EXPECT_LT(examined(400) - examined(200), 200U * 16U);
}

// Every test file of a project has a class on the same `TestCase`, and what that may be built on
// is the same for all of them. Rails: 34 s to index, and 8 s of it left.
TEST(RubyConstants, WhatABasesNameMayStandForIsWalkedOnceForAllFiles) {
    const auto examined = [](int files) {
        Files all;
        std::string bases = "module Checks\n  class TestCase < Base0\n  end\nend\n"
                            "module Mail\n  class TestCase < Base0\n  end\nend\n";
        for (int i = 0; i < 100; ++i) {
            bases +=
                "class Base" + std::to_string(i) + " < Base" + std::to_string(i + 1) + "\nend\n";
        }
        all.emplace("bases.rb", bases);
        for (int i = 0; i < files; ++i) {
            const auto n = std::to_string(i);
            all.emplace("t" + n + ".rb", "class T" + n +
                                             " < TestCase\n  def f\n    One.new\n"
                                             "    Two.new\n  end\nend\n");
        }
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, all);
        return g.resolver().stats().candidates_examined;
    };
    EXPECT_LT(examined(60) - examined(30), 30U * 40U) << "a hundred classes each, walked again";
}

// Nothing says which `TestCase` a test is on: one of them, or what one is built on, may have the
// constant, and then the top level's is no certain answer.
TEST(RubyConstants, AConstantFarUpAnUnprovenBaseLeavesTheTopLevelsInDoubt) {
    const auto found = edges(
        {{"bases.rb", "module Checks\n  class TestCase < Far\n  end\nend\n"
                      "module Mail\n  class TestCase\n  end\nend\n"
                      "class Far\n  Held = Struct.new(:a)\nend\n"},
         {"top.rb", "class Held\nend\nclass Free\nend\n"},
         {"t1.rb", "class T1 < TestCase\n  def f\n    Held.new\n    Free.new\n  end\nend\n"},
         {"t2.rb", "class T2 < TestCase\n  def f\n    Held.new\n    Free.new\n  end\nend\n"}});
    for (const std::string test : {"t1.rb:T1", "t2.rb:T2"}) {
        expect(found, test + "::f -instantiates[name_unique]-> top.rb:Free");
        for (const std::string held : {"bases.rb:Far::Held", "top.rb:Held"}) {
            expect(found, test + "::f -instantiates_candidate[heuristic of 2]-> " + held);
        }
    }
}

// The top level's path past a guarded include is looked up once per file, and
// no further than the candidate cap, however many references ask and however
// many files reopen it. Beside the same class with the include a statement,
// neither more references nor more reopenings cost more.
TEST(RubyConstants, TheTopLevelPathPastAGuardedIncludeIsLookedUpOnce) {
    const auto examined = [](const std::string& include, int files_reopening, int references) {
        Files files;
        for (int i = 0; i < files_reopening; ++i) {
            files["shop" + std::to_string(i) + ".rb"] = kShop;
        }
        files["b.rb"] = "module B\n  module Shop\n    class Repo\n    end\n  end\nend\n";
        std::string c = "class C\n" + include + "  def f\n";
        for (int i = 0; i < references; ++i) {
            c += "    Shop::Repo.new\n";
        }
        files["c.rb"] = c + "  end\nend\n";
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        return static_cast<double>(g.resolver().stats().candidates_examined);
    };
    const std::string guarded = "  include B if ENV['X']\n";
    const std::string always = "  include B\n";
    const auto more_references = [&](const std::string& include) {
        return examined(include, 100, 400) - examined(include, 100, 200);
    };
    EXPECT_LT(more_references(guarded), more_references(always) + 200 * 8);
    const auto more_files = [&](const std::string& include) {
        return examined(include, 400, 1) - examined(include, 200, 1);
    };
    EXPECT_LT(more_files(guarded), more_files(always) + 50);
}

// No ancestor holds it: the top level's, certain as before.
TEST(RubyConstants, AnAncestorWithoutTheNameLeavesTheTopLevels) {
    const auto found =
        edges({{"shop.rb", kShop},
               {"base.rb", "class Base\n  def audit\n  end\nend\n"},
               {"c.rb", "class C < Base\n  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    expect(found, "c.rb:C::f -instantiates[resolved]-> shop.rb:Shop::Repo");
    expect(found, "c.rb:C::f -calls[resolved]-> shop.rb:Shop::Repo::find");
}

// `extend M` gives M's methods to the class itself: M is no ancestor its
// instances' code looks a constant up in, nor is one `class << self` includes.
TEST(RubyConstants, AnExtendedModulesConstantIsNotTheClasses) {
    for (const std::string extend :
         {"  extend M\n", "  class << self\n    include M\n  end\n",
          "  class << self\n    extend M\n  end\n", "  extend M if ENV['X']\n"}) {
        SCOPED_TRACE(extend);
        const auto found = edges(
            {{"shop.rb", kTopShop},
             {"m.rb", "module M\n" + kShopIn},
             {"c.rb", "class C\n" + extend + "  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
        expect(found, "c.rb:C::f -calls[resolved]-> shop.rb:Shop::Repo::find");
        expect_none(found, "-> m.rb:M::Shop");
    }
}

// The superclass's `Shop` holds no `Repo` of its own but inherits one: Ruby
// looks the rest of the path up in that `Shop`'s ancestors, never the top level.
TEST(RubyConstants, ThePathsRestIsLookedUpInItsOwnersAncestors) {
    const auto found =
        edges({{"catalog.rb", "class Catalog\n  class Repo\n    def find\n    end\n  end\nend\n"},
               {"base.rb", "class Base\n  class Shop < Catalog\n  end\nend\n"},
               {"shop.rb", kTopShop},
               {"c.rb", "class C < Base\n  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    expect(found, "c.rb:C::f -instantiates[resolved]-> catalog.rb:Catalog::Repo");
    expect(found, "c.rb:C::f -calls[resolved]-> catalog.rb:Catalog::Repo::find");
    expect_none(found, "-> shop.rb:");
}

} // namespace
