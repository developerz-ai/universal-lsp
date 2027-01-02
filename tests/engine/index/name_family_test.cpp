// What a rename asks of a method and of those it has to be called like (engine/index/
// name_family.hpp), told as one symbol's.
#include "engine/index/callers.hpp"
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
        {"defdelegate open(n), to: # not Box\n  # nor Desk\n  Till", "Till", ""},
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

TEST_F(NameFamily, LaterRelationshipAndFileLimitsSurviveMerging) {
    Files files{{"a.php",
                 "<?php\nclass Control { function idle() {} }\n"
                 "trait Soft { function perform() {} }\n"
                 "class Base { function perform(int $n) {} function perform(string $s) {} }\n"
                 "class User extends Base { use Soft; }\n"},
                {"use.php", "<?php\nfunction run($x) { $x->perform(); }\n"}};
    for (int i = 0; i < 40; ++i) {
        files.front().second += "class M" + std::to_string(i) + " { function perform() {} }\n";
    }
    load(files);
    const auto control = node("Control::idle");
    const auto soft = node("Soft::perform");
    indexer::NameScan scan{.root = repo(), .most_parsed = 0};
    const auto each = indexer::unexplained_uses(*snap_, std::vector{control, soft}, scan);
    ASSERT_EQ(each.size(), 2U);
    ASSERT_TRUE(each[0].complete);
    ASSERT_EQ(each[0].unread, 0U);
    ASSERT_FALSE(each[0].relationship_limited);
    ASSERT_TRUE(each[1].relationship_limited);
    ASSERT_TRUE(each[1].left);
    ASSERT_GT(each[1].unread, 0U);
    for (bool late : {false, true}) {
        scan.expired = late ? std::function<bool()>([] { return true; }) : nullptr;
        const auto uses = indexer::family_uses(
            *snap_, {.nodes = {control, soft}, .together = {}, .outside = {}}, scan);
        EXPECT_TRUE(uses.relationship_limited);
        EXPECT_FALSE(uses.complete);
        EXPECT_EQ(uses.left, !late);
        EXPECT_GT(uses.unread, 0U);
    }
}

TEST_F(NameFamily, AUniqueMethodNeedsNoBesideWalk) {
    for (const std::string language : {"python", "java"}) {
        SCOPED_TRACE(language);
        std::string code = language == "python" ? "class Base:\n    def unique(self): pass\n"
                                                : "class Base { public void unique() {} }\n";
        for (int i = 0; i < 257; ++i) {
            code += "\nclass Sub" + std::to_string(i) +
                    (language == "python" ? "(Base): pass\n" : " extends Base {}\n");
        }
        load({{language == "python" ? "a.py" : "A.java", code}});
        const auto method = node("Base.unique");
        const auto beside = indexer::overridden_beside(*snap_, method, 256);
        EXPECT_TRUE(beside.complete);
        EXPECT_TRUE(beside.targets.empty());
        const auto uses = indexer::unexplained_uses(*snap_, method, {.root = repo()});
        EXPECT_TRUE(uses.complete);
        EXPECT_FALSE(uses.relationship_limited);
    }
}

} // namespace
} // namespace ulsp::test
