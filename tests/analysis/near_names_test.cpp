// The walk over the sorted names that finds the misspelt one (PrefixIndex::near_names), held
// against measuring every name.
#include "analysis/search/prefix.hpp"
#include "analysis/search/query_parse.hpp"
#include "engine/core/nearest.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Found = std::map<std::uint32_t, std::size_t>; // row to edits

search::PrefixIndex index_of(const std::vector<std::string>& names) {
    search::PrefixIndex index;
    for (std::uint32_t row = 0; row < names.size(); ++row) {
        index.add(row, names[row]);
    }
    index.finish();
    return index;
}

Found near_names(const search::PrefixIndex& index, std::string_view name, std::size_t edits) {
    Found out;
    index.near_names(name, edits, [&](std::uint32_t row, std::size_t d) {
        EXPECT_TRUE(out.emplace(row, d).second) << "row " << row << " found twice";
    });
    return out;
}

TEST(NearNames, EachKindOfSlipIsOneEdit) {
    const auto index = index_of({"Flask", "flask_app", "mask", "Flask"});
    EXPECT_EQ(near_names(index, "Flsk", 1), (Found{{0, 1}, {3, 1}})) << "dropped";
    EXPECT_EQ(near_names(index, "Flassk", 1), (Found{{0, 1}, {3, 1}})) << "doubled";
    EXPECT_EQ(near_names(index, "Flosk", 1), (Found{{0, 1}, {3, 1}})) << "changed";
    EXPECT_EQ(near_names(index, "Falsk", 1), (Found{{0, 1}, {3, 1}})) << "swapped";
    EXPECT_EQ(near_names(index, "FLASK", 1), (Found{{0, 0}, {3, 0}})) << "case is no slip";
    EXPECT_EQ(near_names(index, "lask", 1), (Found{{0, 1}, {2, 1}, {3, 1}}));
    EXPECT_EQ(near_names(index, "Flsk", 0), Found{});
}

TEST(NearNames, NothingIsNearNothingOrWhatNobodyTypes) {
    EXPECT_EQ(near_names(index_of({}), "Flask", 2), Found{});
    EXPECT_EQ(near_names(index_of({"a", "Flask"}), "", 2), Found{});
    EXPECT_EQ(near_names(index_of({"a", "Flask"}), "::", 2), Found{});
    const std::string longest(128, 'a');
    const auto index = index_of({longest, longest + "a", longest + "aaaa", "b"});
    EXPECT_EQ(near_names(index, longest, 1), (Found{{0, 0}, {1, 1}}));
    EXPECT_EQ(near_names(index, longest + "a", 1), Found{});
}

// A small alphabet: names that share beginnings, hold each other and swap neighbours.
TEST(NearNames, TheWalkFindsWhatMeasuringEveryNameFinds) {
    std::mt19937 rng(20261225);
    const auto word = [&](std::size_t longest) {
        std::string out;
        for (std::size_t n = 1 + rng() % longest; n != 0; --n) {
            out += static_cast<char>('a' + rng() % 3);
        }
        return out;
    };
    std::vector<std::string> names;
    for (int i = 0; i < 3000; ++i) {
        names.push_back(word(9));
    }
    const auto index = index_of(names);
    for (int i = 0; i < 300; ++i) {
        const std::string asked = word(10);
        const std::size_t edits = rng() % 4;
        Found every;
        for (std::uint32_t row = 0; row < names.size(); ++row) {
            if (const auto d = ulsp::core::edit_distance(asked, names[row]); d <= edits) {
                every.emplace(row, d);
            }
        }
        ASSERT_EQ(near_names(index, asked, edits), every) << asked << " within " << edits;
    }
}

} // namespace
