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

} // namespace
