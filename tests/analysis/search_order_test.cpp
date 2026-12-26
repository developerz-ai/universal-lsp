// The order of the answers to a name typed: the name itself, then what starts with it, has it
// as a word, has it anywhere, and last what has its letters. How much a definition is used
// orders the ones that match alike and never lifts one over a better match.
#include "analysis/index/symbol_table.hpp"
#include "analysis/search/fuzzy.hpp"
#include "analysis/search/query_parse.hpp"
#include "analysis/search/symbol_search.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Names = std::vector<std::string>;

/// Methods of `Holder`s in one file each. The later one is named, the more it is used: the
/// last has most of the graph's rank, so that a use counts wherever it is let count.
class SearchOrder : public testing::Test {
protected:
    void define(const std::vector<std::pair<std::string, std::string>>& holder_and_name,
                const std::string& directory = "lib/") {
        for (const auto& [holder, name] : holder_and_name) {
            std::string text = "class ";
            text.append(holder).append("\n  def ").append(name).append("\n    1\n  end\nend\n");
            table_.add_file(directory + "f" + std::to_string(++files_) + ".rb",
                            test::extract("ruby", text), text);
        }
        const auto rows = table_.size();
        for (index::Row r = 0; r < rows; ++r) {
            table_.pr_score.set(r, static_cast<float>(r * r) / static_cast<float>(rows * rows));
        }
    }

    Names ask(const std::string& query, std::size_t limit = 50) const {
        const search::SymbolSearch search(table_);
        Names out;
        float before = std::numeric_limits<float>::infinity();
        for (const auto& hit : search.search(query, {.limit = limit, .focus_path = {}})) {
            EXPECT_LE(hit.score, before) << query << ": larger is better";
            before = hit.score;
            if (table_.kind[hit.row] == graph::NodeKind::method) {
                out.emplace_back(table_.qualified_name(hit.row));
            }
        }
        return out;
    }

    index::SymbolTable table_;
    std::size_t files_ = 0;
};

TEST_F(SearchOrder, TheNameThenItsStartThenAWordThenAPartThenItsLetters) {
    define({{"H", "let"},
            {"H", "let!"},
            {"H", "letterify"},
            {"H", "at_letters"},
            {"H", "outlet"},
            {"H", "leads_to"},
            {"H", "delete"}});
    const Names all{"H::let",    "H::let!",   "H::letterify", "H::at_letters",
                    "H::delete", "H::outlet", "H::leads_to"};
    EXPECT_EQ(ask("let"), all) << "delete is used the most, and has `let` inside";
    for (std::size_t limit = 1; limit < 5; ++limit) {
        const auto some = ask("let", limit);
        EXPECT_EQ(some, Names(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(some.size())))
            << "cut at " << limit;
        EXPECT_EQ(some.size(), limit);
    }
}

TEST_F(SearchOrder, TheSpellingTypedComesBeforeOneThatDiffersInCaseOrMarks) {
    define({{"A", "Total"}, {"B", "total?"}, {"C", "total"}});
    EXPECT_EQ(ask("Total").front(), "A::Total");
    EXPECT_EQ(ask("total").front(), "C::total");
    EXPECT_EQ(ask("total?").front(), "B::total?") << "one word with a mark is a name, no question";
    EXPECT_EQ(ask("TOTAL"), (Names{"C::total", "B::total?", "A::Total"})) << "alike: by use";
}

TEST_F(SearchOrder, WhatIsWhereTheQuerySaysComesBeforeWhatIsNot) {
    define({{"Cart", "total"}, {"Order", "total"}, {"Order", "total_tax"}});
    EXPECT_EQ(ask("Cart#total"), (Names{"Cart::total", "Order::total", "Order::total_tax"}));
    EXPECT_EQ(ask("Cart.total").front(), "Cart::total");
    EXPECT_EQ(ask("f1.rb:total"), (Names{"Cart::total", "Order::total", "Order::total_tax"}));
    // Nothing of that name there: the name elsewhere, and what the file does have.
    EXPECT_EQ(ask("f3.rb:total").front(), "Order::total_tax");
}

TEST_F(SearchOrder, OfSeveralNamesEachOnesOwnComesFirst) {
    define({{"H", "open_pool"}, {"H", "close_pool"}, {"H", "reopen_pools"}, {"H", "close_pools"}});
    const auto hits = ask("open_pool close_pool");
    ASSERT_GE(hits.size(), 4U);
    EXPECT_EQ(Names(hits.begin(), hits.begin() + 2), (Names{"H::close_pool", "H::open_pool"}));
}

// A name may have thousands of definitions: where each stands is asked once, not whenever two of
// them are compared.
TEST_F(SearchOrder, WhereADefinitionStandsIsLookedUpOnce) {
    constexpr std::size_t kMany = 100;
    define(std::vector<std::pair<std::string, std::string>>(kMany, {"H", "till_sheet"}));
    const search::SymbolSearch search(table_);
    std::size_t asked = 0;
    const auto found = search.joined(search.read("till sheet"), [&](std::string_view path) {
        ++asked;
        return path == "lib/f100.rb";
    });
    ASSERT_EQ(found.size(), 8U);
    EXPECT_EQ(table_.path(found.front().row), "lib/f99.rb") << "the most used one not lowered";
    EXPECT_EQ(asked, kMany);
}

// Of the routes of one path, the one that a server would run. The others are used more.
TEST_F(SearchOrder, ARouteIsTheOneTheMethodAndTheWordsOfThePathMean) {
    const std::string text = "Route::get('/', 'Home@index');\n"
                             "Route::match(['put', 'patch'], '/photos/{photo}', 'Photos@update');\n"
                             "Route::get('/photos/create', 'Photos@create');\n"
                             "Route::any('/hook', 'Hooks@run');\n"
                             "Route::get('/photos/{photo}', 'Photos@show');\n"
                             "Route::delete('/photos/{photo}', 'Photos@destroy');\n";
    table_.add_file("routes/web.php", test::extract("php", "<?php\n" + text), "<?php\n" + text);
    const auto rows = table_.size();
    for (index::Row r = 0; r < rows; ++r) {
        table_.pr_score.set(r, static_cast<float>(r) / static_cast<float>(rows));
    }
    const search::SymbolSearch search(table_);
    const auto first = [&](std::string_view query) {
        const auto hits = search.search(query, {.limit = 10, .focus_path = {}});
        return hits.empty() ? "<nothing>" : std::string(table_.name(hits.front().row));
    };
    EXPECT_EQ(first("GET /"), "GET /");
    EXPECT_EQ(first("PATCH /photos/7"), "PUT|PATCH /photos/{photo}");
    EXPECT_EQ(first("PUT|PATCH /photos/{photo}"), "PUT|PATCH /photos/{photo}");
    EXPECT_EQ(first("GET /photos/7"), "GET /photos/{photo}");
    EXPECT_EQ(first("GET /photos/create"), "GET /photos/create");
    EXPECT_EQ(first("POST /hook"), "ANY /hook");
}

TEST_F(SearchOrder, ATestOrAnotherProjectsCodeOfThatVeryNameStillComesBeforeALikeness) {
    define({{"Spec", "checkout"}}, "test/");
    define({{"Shop", "checkout_all"}});
    EXPECT_EQ(ask("checkout"), (Names{"Spec::checkout", "Shop::checkout_all"}));
}

// A heading or a config key that is the very word comes after the code that has it in its
// name, and before code that has its letters by chance.
TEST_F(SearchOrder, AConfigKeyComesBeforeCodeThatHasTheNameByChance) {
    define({{"H", "delete"}, {"H", "letters"}});
    const std::string keys = "let:\n  a: 1\n";
    table_.add_file("config/app.yml", test::extract("yaml", keys), keys);
    const search::SymbolSearch search(table_);
    Names names;
    for (const auto& hit : search.search("let", {.limit = 10, .focus_path = {}})) {
        names.emplace_back(table_.qualified_name(hit.row));
    }
    EXPECT_EQ(names, (Names{"H::letters", "let", "H::delete"}));
}

TEST(FuzzyMatchKind, SaysHowTheNameHoldsThePattern) {
    using search::Match;
    const auto how = [](std::string_view pattern, std::string_view name) {
        return search::FuzzyPattern(pattern).match(name).value().how;
    };
    EXPECT_EQ(how("let", "let"), Match::same);
    EXPECT_EQ(how("let", "Let!"), Match::same);
    EXPECT_EQ(how("let", "letterify"), Match::start);
    EXPECT_EQ(how("parseConf", "parse_config"), Match::start);
    EXPECT_EQ(how("let", "NOTE_LETTERS"), Match::word);
    EXPECT_EQ(how("let", "deleteLet"), Match::word) << "the better of two places";
    EXPECT_EQ(how("let", "delete"), Match::inside);
    EXPECT_EQ(how("let", "leads_to"), Match::letters);
}

} // namespace
