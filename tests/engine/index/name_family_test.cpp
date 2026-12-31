// What a rename asks of a method and of those it has to be called like (engine/index/
// name_family.hpp), told as one symbol's.
#include "engine/index/name_family.hpp"
#include "index/delegates.hpp"
#include "name_uses_fixture.hpp"

#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

using Nodes = std::set<std::uint32_t>;

class NameFamily : public NameUses {
protected:
    Nodes family(const std::string& spec) const {
        const auto found = indexer::name_family(*snap_, node(spec), {.root = repo()}).nodes;
        return {found.begin(), found.end()};
    }
};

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

// Python writes `self.__own` as `_Box__own` in one and `_Tin__own` in the other, and leaves
// `__state__` as it is: a rename of that in one class alone broke the other.
TEST_F(NameFamily, OnlyANameThatPythonChangesIsOfOneClass) {
    load({{"app/box.py", "class Box:\n    def __init__(self):\n        self.__state__ = 1\n"
                         "        self.__own = 1\n"},
          {"app/tin.py", "from app.box import Box\n\n\nclass Tin(Box):\n    def go(self):\n"
                         "        self.__state__ = 2\n        self.__own = 2\n"}});
    const Nodes both{node("Box.__state__"), node("Tin.__state__")};
    ASSERT_EQ(both.size(), 2U);
    EXPECT_EQ(family("Box.__state__"), both);
    EXPECT_EQ(family("Tin.__state__"), both);
    EXPECT_EQ(family("Box.__own"), Nodes{node("Box.__own")});
    EXPECT_EQ(family("Tin.__own"), Nodes{node("Tin.__own")});
}

// The walk ended at 256 classes, and a rename left the attribute of the others as it was.
TEST_F(NameFamily, AnAttributeIsThatOfEveryClassBelow) {
    constexpr int kClasses = 300;
    std::string code = "class Box:\n    def __init__(self):\n        self.size = 0\n";
    for (int i = 0; i < kClasses; ++i) {
        code += "\n\nclass Tin" + std::to_string(i) +
                "(Box):\n    def go(self):\n        self.size = 1\n";
    }
    load({{"app/box.py", code}});
    const auto all = family("Box.size");
    EXPECT_EQ(all.size(), std::size_t{kClasses} + 1);
    EXPECT_EQ(family("Tin" + std::to_string(kClasses - 1) + ".size"), all);
}

// The options of a `defdelegate` are what it says behind its head: no string and no comment is one.
TEST(Delegated, AreTheOptionsAndNothingElseOfTheStatement) {
    struct Case {
        std::string_view text;
        std::string_view to;
        std::string_view as;
    };

    const std::vector<Case> cases{
        {"defdelegate open(n), to: Till", "Till", ""},
        {"defdelegate open(n), to: Shop.Till, as: :low", "Shop.Till", ":low"},
        {"defdelegate open(n), as: :low,\n  to: Till", "Till", ":low"},
        {"defdelegate(open(n), to: Till)", "Till", ""},
        {"defdelegate open(n \\\\ \" as: fake\"), to: Till", "Till", ""},
        {"defdelegate open(n \\\\ \"to: \\\" as: x\"), to: Till", "Till", ""},
        {"defdelegate open(n \\\\ ' to: x'), to: Till", "Till", ""},
        {"defdelegate open(n \\\\ \"#{f(\" as: x\")} to: y\"), to: Till", "Till", ""},
        {"defdelegate open(n \\\\ \"\"\"\n as: \"x\"\n\"\"\"), to: Till", "Till", ""},
        {"defdelegate open(n \\\\ ~s( as: x)), to: Till", "Till", ""},
        {"defdelegate open(n \\\\ [to: 1, as: 2]), to: Till", "Till", ""},
        {"defdelegate open?(n \\\\ ?\"), to: Till", "Till", ""},
        {"defdelegate open(n), # not to: Box, as: :go\n  to: Till", "Till", ""},
        {"defdelegate open(n \\\\ \"", "", ""},
        {"defdelegate open(n)", "", ""},
        {"defdelegate", "", ""},
        {"def open(n), to: Till", "", ""},
    };
    for (const Case& each : cases) {
        const auto said = indexer::delegated(each.text);
        EXPECT_EQ(said.to, each.to) << each.text;
        EXPECT_EQ(said.as, each.as) << each.text;
    }
}

} // namespace
} // namespace ulsp::test
