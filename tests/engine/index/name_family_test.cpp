// What a rename asks of a method and of those it has to be called like (engine/index/
// name_family.hpp), told as one symbol's.
#include "engine/index/name_family.hpp"
#include "name_uses_fixture.hpp"

#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using NameFamily = NameUses;

// `b.error` is proven to be Box's, so for that one every place is known. For Tin's the file has to
// be parsed, and may not be: that is all that is missing of the two.
TEST_F(NameFamily, WhatIsMissingOfOneIsMissingForItsReasonAlone) {
    Files files{{"app/box.py", "class Box:\n    def error(self):\n        return 1\n\n\n"
                               "class Tin(Box):\n    def error(self):\n        return 2\n"},
                {"app/use.py", "from app.box import Box\n\n\ndef g(x):\n    b = Box()\n"
                               "    b.error()\n    x.error()\n"}};
    for (int i = 0; i < 40; ++i) { // past what a reference may mean: no edge for `x.error()`
        const auto n = std::to_string(i);
        files.emplace_back("many/m" + n + ".py",
                           "class M" + n + ":\n    def error(self):\n        return 1\n");
    }
    load(files);
    const auto box = node("Box.error");
    const auto tin = node("Tin.error");
    const indexer::NameScan scan{.root = repo(), .most_parsed = 0};
    ASSERT_TRUE(indexer::unexplained_uses(*snap_, box, scan).complete);
    ASSERT_TRUE(indexer::unexplained_uses(*snap_, tin, scan).left);
    for (const auto& nodes : {std::vector{box, tin}, std::vector{tin, box}}) {
        const auto uses =
            indexer::family_uses(*snap_, {.nodes = nodes, .together = {}, .outside = {}}, scan);
        EXPECT_FALSE(uses.complete);
        EXPECT_TRUE(uses.left);
        EXPECT_EQ(uses.unread, 1U);
    }
    auto late = scan;
    late.expired = [] { return true; };
    const auto uses =
        indexer::family_uses(*snap_, {.nodes = {box, tin}, .together = {}, .outside = {}}, late);
    EXPECT_FALSE(uses.complete);
    EXPECT_FALSE(uses.left) << "a scan without most_parsed does not read them either";
}

} // namespace
} // namespace ulsp::test
