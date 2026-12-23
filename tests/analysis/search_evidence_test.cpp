// What a definition is asked for by: its name, what holds it, its doc comment and its
// path say so together, a word people write all the time says little, and a field that
// counts what is done is not what does it.
#include "analysis/index/symbol_table.hpp"
#include "analysis/search/bm25.hpp"
#include "analysis/search/symbol_search.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// Functions of a few lines, each named for one word of a comment below: what a search
/// that looks at names alone would answer with.
std::string named_for(const std::vector<std::string>& words) {
    std::string out;
    for (const auto& word : words) {
        out += "def " + word + "(self):\n    self.log()\n    self.save()\n    return self\n\n\n";
    }
    return out;
}

const Files kBakery{
    {"src/log.py",
     named_for({"stones", "temperature", "steam", "crust", "edges", "turning", "doubled", "waits",
                "racks", "lights", "unlocks", "sweeps", "locks"})},
    {"src/oven.py",
     "class Oven:\n"
     "    \"\"\"Bakes what is put on its racks.\"\"\"\n\n"
     "    def preheat(self):\n"
     "        \"\"\"Brings the stones up to temperature before the first loaf.\"\"\"\n"
     "        self.fire()\n        self.wait()\n        return self\n\n"
     "    def vent(self):\n"
     "        \"\"\"Lets steam out once the crust has set.\"\"\"\n"
     "        self.flap.open()\n        self.wait()\n        return self\n"},
    {"src/dough.py", "class Dough:\n"
                     "    def fold(self):\n"
                     "        \"\"\"Traps air by turning the edges in, up to four times.\"\"\"\n"
                     "        self.turn()\n        self.turn()\n        return self\n\n"
                     "    def rest(self):\n"
                     "        \"\"\"Covers it up and waits until it has doubled.\"\"\"\n"
                     "        self.cover()\n        self.wait()\n        return self\n"},
    {"src/stats.py", "class Stats:\n    fold_count = 0\n    first = 0\n\n"
                     "    def steam_count(self):\n        return self.steam\n\n"
                     "    def step_up(self):\n        self.level += 1\n        self.log()\n"
                     "        return self\n"},
    {"src/shift.py", "def open_shop():\n    \"\"\"Puts the lights up and unlocks.\"\"\"\n"
                     "    lights()\n    unlock()\n    return True\n\n\n"
                     "def close_shop():\n    \"\"\"Sweeps up, then locks.\"\"\"\n"
                     "    sweep()\n    lock()\n    return True\n"},
    {"src/bell.rs", "/// Chimes twice at noon.\n#[inline]\npub fn ring() {\n    strike();\n"
                    "    strike();\n}\n"},
    {"docs/oven-loaf.md", "# Price list\n"},
};

class SearchEvidence : public testing::Test {
protected:
    SearchEvidence() {
        test::load(graph_, kBakery);
        for (const auto& [path, text] : kBakery) {
            table_.add_file(path, graph_.resolver().surface(*graph_.resolver().find(path)), text,
                            {});
        }
    }

    std::vector<std::string> ask(const std::string& query) const {
        const search::SymbolSearch search(table_);
        std::vector<std::string> out;
        for (const auto& hit : search.search(query, {.limit = 50, .focus_path = {}})) {
            out.emplace_back(table_.qualified_name(hit.row));
        }
        return out;
    }

    std::string first(const std::string& query) const {
        const auto hits = ask(query);
        return hits.empty() ? "" : hits.front();
    }

    /// Where `name` is in the answer; past its end when it is not.
    std::size_t place(const std::string& query, const std::string& name) const {
        const auto hits = ask(query);
        return static_cast<std::size_t>(std::ranges::find(hits, name) - hits.begin());
    }

    graph::CodeGraph graph_{parse::LanguageRegistry::builtin()};
    index::SymbolTable table_;
};

TEST_F(SearchEvidence, TheFirstSentenceOfADocCommentFindsWhatItIsOn) {
    std::size_t asked = 0;
    for (index::Row r = 0; r < table_.size(); ++r) {
        const std::string doc(table_.doc_head(r));
        if (doc.empty()) {
            continue;
        }
        EXPECT_EQ(first(doc), table_.qualified_name(r)) << doc;
        ++asked;
    }
    EXPECT_EQ(asked, 8U);
}

TEST(SearchRarity, AWordPeopleWriteAllTheTimeWeighsLittle) {
    // In as many rows each: `tray` in names, `up` in comments.
    search::Bm25Index index;
    for (std::uint32_t row = 0; row < 30; ++row) {
        const bool said = row % 3 == 0;
        index.add(row, {.name = row % 3 == 1 ? "tray" : "shelf",
                        .qualified_name = "shelf",
                        .path = "shop",
                        .doc_head = said ? "Sets it up." : ""});
    }
    index.finish();
    const search::Bm25Index::Part part{&index, 0};
    const auto rarity = [&](std::string_view term) {
        return search::Bm25Index::rarity(std::span(&part, 1), term);
    };
    EXPECT_LT(rarity("up"), rarity("trai") / 2) << "stemmed: tray";
    EXPECT_LT(rarity("trai"), rarity("oven")) << "which nothing has";
    EXPECT_FLOAT_EQ(rarity("oven"), 1.0F);
}

TEST_F(SearchEvidence, WhatDoesItComesBeforeWhatCountsIt) {
    const std::string query = "how does it fold";
    EXPECT_EQ(first(query), "Dough.fold");
    EXPECT_LT(place("how does steam get out", "Oven.vent"),
              place("how does steam get out", "Stats.steam_count"));
}

TEST_F(SearchEvidence, ATopicListsWhatIsNamedForItOrHasBothWords) {
    const auto hits = ask("oven loaf");
    const auto listed = [&](const std::string& name) {
        return std::ranges::find(hits, name) != hits.end();
    };
    EXPECT_TRUE(listed("Oven"));
    EXPECT_TRUE(listed("Oven.preheat")) << "held by one, and says the other";
    EXPECT_FALSE(listed("Oven.vent")) << "held by one, and that is all";
    EXPECT_FALSE(listed("Price list")) << "only its file is called so";
    // A file's path is said of all it holds: those come when nothing else does.
    const auto by_path = ask("shift floor");
    EXPECT_TRUE(std::ranges::find(by_path, "open_shop") != by_path.end());
}

} // namespace
