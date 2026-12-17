// Which constant a Ruby name in a class means (ruby_constants.cpp): the
// nesting around it, then the ancestors the workspace shows, then the top
// level. An ancestor outside the workspace is assumed to hold no constant.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g;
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

// An `include` the class body runs under a condition may not run: with it
// `Item` is M::Item, without it ::Item. Both are answers, neither certain.
TEST(RubyConstants, AGuardedIncludeLeavesBothAnswers) {
    for (const std::string include :
         {"  include M if ENV['X']\n", "  if ENV['X']\n    include M\n  end\n",
          "  unless ENV['X']\n    include M\n  end\n",
          "  case ENV['X']\n  when 'a' then include M\n  end\n"}) {
        const auto found =
            edges({{"items.rb", kItems},
                   {"c.rb", "class C\n" + include + "  def f\n    Item.new.put\n  end\nend\n"}});
        expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> items.rb:M::Item");
        expect(found, "c.rb:C::f -instantiates_candidate[heuristic of 2]-> items.rb:Item");
        expect_none(found, "c.rb:C::f -instantiates[resolved]");
        expect_none(found, "c.rb:C::f -calls[resolved]");
    }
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
               {"a.rb", "module A\n  class Base\n  end\nend\n"},
               {"b.rb", "module B\n  class Base\n  end\nend\n"},
               {"c.rb", "class C < Base\n  def f\n    Shop::Repo.new.find\n  end\nend\n"}});
    expect_none(found, "c.rb:C::f -calls[resolved]");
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
        graph::CodeGraph g;
        test::load(g, {{"shop.rb", kShop}, {"c.rb", c + "  end\nend\n"}});
        return g.resolver().stats().candidates_examined;
    };
    // 200 more references, each a few lookups: not 64 bases each.
    EXPECT_LT(examined(400) - examined(200), 200U * 16U);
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

} // namespace
