// The names a scan asks about are found at the same places, whether they are searched for one by
// one or all in one pass over the words (index/asked_words.hpp).
#include "index/asked_words.hpp"
#include "index/large_text.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {
namespace {

using Places = std::vector<std::pair<std::string, std::uint32_t>>;

Places places(const std::vector<std::string_view>& names, std::string_view text) {
    Places out;
    EXPECT_TRUE(AskedWords(names).in(
        text, [&](std::size_t n, std::uint32_t at) { out.emplace_back(names[n], at); }));
    std::ranges::sort(out);
    return out;
}

/// Each name asked about alone: searched for in the text as it is.
Places one_by_one(const std::vector<std::string_view>& names, std::string_view text) {
    Places out;
    for (const auto name : names) {
        const auto found = places({name}, text);
        out.insert(out.end(), found.begin(), found.end());
    }
    std::ranges::sort(out);
    return out;
}

TEST(AskedWords, ANameIsFoundByAWordInsideIt) {
    const std::vector<std::string_view> names{"font.size", "size", "#size", "empty?", "==", "font"};
    EXPECT_EQ(places(names, "font.size #size size() x.empty? a==b fontsize font.sizes empty"),
              (Places{{"#size", 10},
                      {"==", 33},
                      {"empty?", 25},
                      {"font", 0},
                      {"font", 46},
                      {"font.size", 0},
                      {"size", 5},
                      {"size", 11},
                      {"size", 16}}));
}

TEST(AskedWords, OnePassFindsWhatASearchForEachFinds) {
    std::mt19937 random(7); // NOLINT(cert-msc32-c,cert-msc51-cpp): the same texts every run
    const std::string_view bytes = "aab.?# =$_";
    const auto text = [&](std::size_t size) {
        std::string out(size, ' ');
        std::ranges::generate(out, [&] { return bytes[random() % bytes.size()]; });
        return out;
    };
    std::size_t found = 0;
    for (int round = 0; round < 300; ++round) {
        std::vector<std::string> made;
        for (int i = 0; i < 12; ++i) {
            made.push_back(text(1 + random() % 4));
        }
        std::ranges::sort(made);
        const auto again = std::ranges::unique(made);
        made.erase(again.begin(), again.end());
        const std::vector<std::string_view> names(made.begin(), made.end());
        const std::string in = text(200);
        const auto all = places(names, in);
        EXPECT_EQ(all, one_by_one(names, in)) << in;
        found += all.size();
    }
    EXPECT_GT(found, 10'000U);
}

// Wherever the text is cut, a name that goes over the cut is found, and no part of a longer one is.
TEST(AskedWords, PiecesOfATextHaveTheNamesOfTheWhole) {
    const std::vector<std::string_view> names{"empty?", "load", "load.size",
                                              "x",      "y",    "\xF0\x9F\x8E\x89till"};
    const AskedWords asked(names);
    const auto in_pieces = [&](std::string_view text, std::size_t size) {
        NamesInPieces pieces(asked, names);
        for (std::size_t at = 0; at < text.size(); at += size) {
            EXPECT_TRUE(pieces.add(text.substr(at, size), at + size >= text.size()));
        }
        return pieces.written();
    };
    for (const std::string_view text :
         {"load", "loader\r\nload", "reload load_all load.sizes", "load.size", "a.empty?\r\nx",
          "empty", "\xF0\x9F\x8E\x89till \xF0\x9F\x8E\x89", "till x\xF0\x9F\x8E\x89 y", "yy y",
          "xy"}) {
        std::vector<std::string_view> whole;
        for (const auto& [name, at] : places(names, text)) {
            whole.push_back(*std::ranges::find(names, name));
        }
        const auto again = std::ranges::unique(whole);
        whole.erase(again.begin(), again.end());
        for (std::size_t size = 1; size <= text.size(); ++size) {
            EXPECT_EQ(in_pieces(text, size), whole) << text << " by " << size;
        }
    }
}

} // namespace
} // namespace ulsp::indexer
