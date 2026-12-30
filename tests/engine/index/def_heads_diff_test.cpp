// What stands before a definition and is of it alone: a decorator, an attribute, a template's
// head. The grammars have most of them outside of the definition, and a change of one was no change
// of anything (`changes_since`: 0 definitions changed).
#include "engine/index/symbol_diff.hpp"
#include "index_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class DefHeadsDiff : public IndexFixture {
protected:
    /// What a diff says of `path` when `text` takes the place of what was there.
    std::vector<std::string> changed(const std::string& path, const std::string& text) {
        const auto before = snap_;
        spit(repo() / path, text);
        index_ = open();
        snap_ = index_->settle().snapshot;
        std::vector<std::string> out;
        if (before == nullptr) {
            return out;
        }
        EXPECT_TRUE(index_->checkpoint().has_value());
        const auto deltas = indexer::symbol_diff(*before, *snap_);
        for (const auto& d : deltas) {
            const auto change = d.change();
            out.push_back((change ? std::string(to_string(*change)) : "none") + " " + d.name);
        }
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

using Changes = std::vector<std::string>;

TEST_F(DefHeadsDiff, WhatIsPutBeforeADefinitionChangesItAlone) {
    struct Case {
        std::string path;
        std::string plain; // `%` for the place of the head
        std::string head;
        std::string other;
        std::string name;
    };

    const std::vector<Case> cases{
        {"a.py", "def one():\n    return 1\n\n\n%def two():\n    return 2\n\n\ndef three(): ...\n",
         "@cache\n", "@app.route(\n    \"/x\",\n)\n@cache\n", "two"},
        {"b.py", "class Till:\n    def one(self): ...\n\n%    def two(self): ...\n",
         "    @property\n", "    @cached_property\n", "Till.two"},
        {"c.ts", "class Till {\n  one() {}\n%  two() {}\n  three() {}\n}\n", "  @Get('a')\n",
         "  @Get('b')\n", "Till.two"},
        {"src/lib.rs", "pub fn one() {}\n\n%pub fn two() {}\n\npub fn three() {}\n", "#[inline]\n",
         "#[inline(always)]\n", "two"},
        {"lib/till.ex", "defmodule Till do\n  def one, do: 1\n\n%  def two, do: 2\nend\n",
         "  @spec two() :: integer\n", "  @spec two() :: 2\n", "Till.two"},
    };
    const auto with = [](std::string text, const std::string& head) {
        return text.replace(text.find('%'), 1, head);
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.path);
        static_cast<void>(changed(c.path, with(c.plain, "")));
        const auto said = [&](const Changes& all) { // a class has the text of its methods
            return !all.empty() && all.back() == "body " + c.name &&
                   std::ranges::none_of(all, [](const auto& s) {
                       return s.ends_with("one") || s.ends_with("three");
                   });
        };
        EXPECT_TRUE(said(changed(c.path, with(c.plain, c.head)))) << "added";
        EXPECT_TRUE(said(changed(c.path, with(c.plain, c.other)))) << "changed";
        EXPECT_TRUE(said(changed(c.path, with(c.plain, "")))) << "taken away";
    }
}

// A comment is no part of what runs, and a function that moves takes its decorators along.
TEST_F(DefHeadsDiff, ACommentIsNoChangeAndAMoveIsOne) {
    const std::string carried = "@cache\ndef carried(rows):\n    total = sum(rows)\n"
                                "    return total * len(rows) + 1\n";
    static_cast<void>(changed("a.py", carried));
    EXPECT_EQ(changed("a.py", "# of the till\n" + carried), Changes{});
    const auto before = snap_;
    spit(repo() / "a.py", "");
    spit(repo() / "b.py", "import os\n\n\n" + carried);
    index_ = open();
    const auto moved = index_->settle().snapshot;
    const auto deltas = indexer::symbol_diff(*before, *moved);
    const auto pairs = indexer::pair_moves(deltas);
    ASSERT_EQ(pairs.size(), 1U);
    EXPECT_FALSE(pairs[0].renamed);
    // With another one it is not the same any more, and no rename either.
    spit(repo() / "b.py", "import os\n\n\n@lru_cache\n" + carried.substr(carried.find("def")));
    index_ = open();
    EXPECT_TRUE(
        indexer::pair_moves(indexer::symbol_diff(*before, *index_->settle().snapshot)).empty());
}

} // namespace
} // namespace ulsp::test
