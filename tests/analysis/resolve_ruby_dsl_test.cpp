// A bare call in a block: `self` is what it is around the block, unless the method the block is
// given to runs it on another object (RubyLookup::on_another).
#include "edges_from.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::analysis::test::edges_from;
using Files = std::map<std::string, std::string>;

/// What `body` in a test's method leads to, where the test has a `get` of its own.
std::string got(const std::string& body, Files files) {
    files["page_test.rb"] = "class PageTest < Minitest::Test\n  def get(path)\n  end\n"
                            "  def test_page\n    " +
                            body + "\n  end\nend\n";
    return edges_from(files, "PageTest::test_page");
}

const Files kRoutes{{"routes.rb", R"(class Routes
  def draw(&block)
    evaluate(block)
  end

  def evaluate(block)
    Mapper.new.instance_exec(&block)
  end

  def each_route(&block)
    @all.each(&block)
  end

  def open
    yield self
  end
end

class Mapper
  def get(path)
  end
end
)"}};

TEST(RubyDsl, ABlockThatRunsOnAnotherObjectSaysNoMethodForCertain) {
    for (const std::string body :
         {"routes.draw do\n      get \"/page\"\n    end", "routes.draw { get \"/page\" }",
          "routes.draw do\n      %w[a b].each { |x| get x }\n    end",
          "mapper.instance_exec { get \"/page\" }", "mapper.instance_eval do\n get 1\n end"}) {
        const auto edges = got(body, kRoutes);
        EXPECT_NE(edges.find("page_test.rb:PageTest::get?"), std::string::npos) << body << "\n"
                                                                                << edges;
        EXPECT_EQ(edges.find("page_test.rb:PageTest::get "), std::string::npos) << body << "\n"
                                                                                << edges;
    }
}

TEST(RubyDsl, AnyOtherBlockLeavesSelfAsItIs) {
    for (const std::string body : {"routes.each_route { |r| get r }", "routes.open { |r| get r }",
                                   "[1].each { |x| get x }", "assert_raises(Oops) { get 1 }",
                                   "unknown.thing { get 1 }", "get 1", "self.draw { get 1 }"}) {
        const auto edges = got(body, kRoutes);
        EXPECT_NE((edges + " ").find("page_test.rb:PageTest::get "), std::string::npos)
            << body << "\n"
            << edges;
    }
}

TEST(RubyDsl, TheMethodThatRunsItMayBeWrittenLater) {
    auto files = kRoutes;
    const std::string body = "routes.draw { get 1 }";
    files["routes.rb"] = "class Routes\n  def draw\n    yield\n  end\nend\n";
    EXPECT_EQ((got(body, files) + " ").find("PageTest::get?"), std::string::npos);
    EXPECT_NE(got(body, kRoutes).find("PageTest::get?"), std::string::npos);
}

// A limit: `show` is a method of a class without a name, whose `get` is no PageTest's
// (docs/analysis/known-limits.md).
TEST(RubyDsl, AMethodOfAClassWithoutANameIsTakenForTheOneAround) {
    const Files files{{"page_test.rb", "class PageTest < Minitest::Test\n  def get(path)\n  end\n"
                                       "  def test_page\n    Class.new do\n      def show\n"
                                       "        get 1\n      end\n    end\n  end\nend\n"}};
    EXPECT_EQ(edges_from(files, "PageTest::test_page::show"), "page_test.rb:PageTest::get");
}

// `class Async < self` in the body of Report is built on Report.
TEST(RubyBases, AClassBuiltOnTheOneItIsWrittenIn) {
    const Files files{{"a.rb", "class Report\n  def tell(x)\n  end\n  class Async < self\n"
                               "    def tell(x)\n      super\n    end\n  end\nend\n"},
                      {"b.rb", "class Top < self\nend\n"}};
    EXPECT_EQ(edges_from(files, "Report::Async", "extends"), "a.rb:Report");
    EXPECT_EQ(edges_from(files, "Report::Async::tell"), "a.rb:Report::tell");
    EXPECT_EQ(edges_from(files, "Report::Async::tell", "overrides"), "a.rb:Report::tell");
    EXPECT_EQ(edges_from(files, "Top", "extends"), "");
}

const std::string kGemspec = "Gem::Specification.new { |s| s.name = \"x\" }\n";

// Each gem of a repository has its tests, and those of one do not load the other's.
TEST(RubyGems, ATestSeesNoClassOfAnotherGemsTests) {
    const Files files{
        {"a/a.gemspec", kGemspec},
        {"b/b.gemspec", kGemspec},
        {"a/lib/craft.rb", "class Tool\nend\n"},
        {"a/test/cases/name_test.rb",
         "class NameTest < X\n  class Craft\n  end\n  def own\n    Craft.new\n  end\nend\n"},
        {"b/test/models/craft.rb", "class Craft\nend\n"},
        {"b/test/cases/name_test.rb", "require \"models/craft\"\nclass NameTest < X\n"
                                      "  def test_it\n    Craft.new\n  end\n"
                                      "  def test_tool\n    Tool.new\n  end\nend\n"}};
    EXPECT_EQ(edges_from(files, "NameTest::test_it", "instantiates"),
              "b/test/models/craft.rb:Craft");
    EXPECT_EQ(edges_from(files, "NameTest::own", "instantiates"),
              "a/test/cases/name_test.rb:NameTest::Craft");
    EXPECT_EQ(edges_from(files, "NameTest::test_tool", "instantiates"), "a/lib/craft.rb:Tool")
        << "what a gem ships, another may use";
}

TEST(RubyGems, ARequireOfTheOtherGemsFileIsSeen) {
    const Files files{{"a/a.gemspec", kGemspec},
                      {"b/b.gemspec", kGemspec},
                      {"a/test/helper.rb", "class Helper\nend\n"},
                      {"b/test/it_test.rb", "require_relative \"../../a/test/helper\"\n"
                                            "class ItTest < X\n  def test_it\n"
                                            "    Helper.new\n  end\nend\n"}};
    EXPECT_EQ(edges_from(files, "ItTest::test_it", "instantiates"), "a/test/helper.rb:Helper");
}

TEST(RubyGems, OneProjectIsOneGem) {
    const Files files{{"a.gemspec", kGemspec},
                      {"test/models/craft.rb", "class Craft\nend\n"},
                      {"engines/shop/test/it_test.rb",
                       "class ItTest < X\n  def test_it\n    Craft.new\n  end\nend\n"}};
    EXPECT_EQ(edges_from(files, "ItTest::test_it", "instantiates"), "test/models/craft.rb:Craft");
}

// `read.(1)` calls with no name written.
TEST(RubyDsl, ACallWithoutANameIsNoReasonToStop) {
    const Files files{{"till.rb",
                       "class Till\n  def open(&block)\n    read = lambda { |key| key }\n"
                       "    read.(1, &block)\n    instance_eval(&block)\n  end\nend\n"}};
    EXPECT_EQ(edges_from(files, "Till::open"), "");
}

} // namespace
