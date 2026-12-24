// Which SCSS the pinned grammar reads: a sheet it cannot read gives half its names. The forms
// are those of the module system (`@use`), in every sheet written since 2019.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;

TEST(ScssGrammar, ReadsTheModuleSystem) {
    for (const std::string text :
         {"@use 'x/tokens' as t;\n", "@use \"x\" as *;\n", "@use 'x' with ($a: 1px, $b: 2);\n",
          "@forward 'x' show card, $gap;\n", ".a { padding: t.$gap; }\n",
          ".a { @include t.card(1px); }\n", ".a { width: t.rem(3); }\n", "%ph { color: red; }\n",
          ".a { @extend %ph; }\n", ".a-#{$b} { color: red; }\n", ".a { b: \"x#{$c}\"; }\n",
          ".a { b: '#{$c}'; }\n", ".a { &:hover, &-b { c: d; } }\n"}) {
        EXPECT_FALSE(test::extract("scss", text).syntax_errors) << text;
    }
}

// What the grammar has no rule for yet. The sheet keeps its other names.
TEST(ScssGrammar, PinnedAMediaRangeWithACallIsAnError) {
    const auto facts = test::extract(
        "scss", ".a { b: c; }\n@media (width < map.get($m, md)) { .d { e: f; } }\n.g { h: i; }\n");
    EXPECT_TRUE(facts.syntax_errors);
    std::string names;
    for (const auto name : facts.defs.name) {
        names += std::string(facts.str(name)) + " ";
    }
    EXPECT_NE(names.find("a "), std::string::npos) << names;
    EXPECT_NE(names.find("g "), std::string::npos) << names;
}

TEST(ScssGrammar, AClassPutTogetherAtCompileTimeIsNoDefinition) {
    EXPECT_EQ(test::extract("scss", "@each $k in $m { .a-#{$k} { b: c; } }\n").defs.size(), 0U);
}

} // namespace
