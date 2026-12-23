// A search shared between versions of one symbol table: a save appends rows and
// tombstones others, and the next search indexes the appended ones alone. Held
// against a search built from every row after random edits, and its work counted.
#include "analysis/search/symbol_search.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using search::SymbolSearch;

/// A file of `functions` functions whose names no other edit gives.
extract::FileFacts file(std::string_view stem, std::uint32_t edit, std::uint32_t functions) {
    std::string text;
    for (std::uint32_t i = 0; i < functions; ++i) {
        text += "def " + std::string(stem) + "_step" + std::to_string(edit) + "_part" +
                std::to_string(i) + "():\n    pass\n\n";
    }
    return test::extract("python", text);
}

std::map<index::Row, float> found(const SymbolSearch& search, std::string_view query) {
    std::map<index::Row, float> out;
    for (const auto& hit : search.search(query, {.limit = 10'000, .focus_path = {}})) {
        out.emplace(hit.row, hit.score);
    }
    return out;
}

const std::vector<std::string> kNames{"alpha_step3_part1", "beta_step", "part2", "gama_step1",
                                      "delta_step0_part0"};

std::vector<index::Row> rows(const std::map<index::Row, float>& hits) {
    std::vector<index::Row> out;
    for (const auto& [row, score] : hits) {
        out.push_back(row);
    }
    return out;
}

TEST(SearchVersions, AnswersNamesAsASearchOfEveryRowDoesAfterAnyEdits) {
    const std::vector<std::string> stems{"alpha", "beta", "gamma", "delta"};
    std::mt19937 random{20261222};
    const auto below = [&](std::size_t n) { return static_cast<std::uint32_t>(random() % n); };
    index::SymbolTable first;
    first.add_file("src/still.py", file("still", 0, 30), "", {}); // enough rows for text ranking
    for (const auto& stem : stems) {
        first.add_file("src/" + stem + ".py", file(stem, 0, 5), "", {});
    }
    const std::string saved = SymbolSearch::save(first);
    const SymbolSearch built(first);
    index::SymbolTable table = first;
    for (std::uint32_t edit = 1; edit <= 60; ++edit) {
        SCOPED_TRACE("edit " + std::to_string(edit));
        const auto& stem = stems[below(stems.size())];
        table.remove_file("src/" + stem + ".py");
        if (below(4) != 0) {
            table.add_file("src/" + stem + ".py", file(stem, edit, 1 + below(5)), "", {});
        }
        const SymbolSearch fresh(table);
        const SymbolSearch shared(table, built.shared());
        const SymbolSearch loaded(table, saved);
        for (const auto& name : kNames) {
            SCOPED_TRACE(name);
            // Rows, not scores: a name nothing has is ranked by its text too, whose
            // statistics still count the rows that are gone.
            const auto want = rows(found(fresh, name));
            EXPECT_EQ(rows(found(shared, name)), want);
            EXPECT_EQ(rows(found(loaded, name)), want);
            EXPECT_EQ(shared.exact(name), fresh.exact(name));
            EXPECT_EQ(loaded.exact(name), fresh.exact(name));
        }
    }
}

// Rows alone were added: every statistic of the text ranking is the same too.
TEST(SearchVersions, ScoresAsASearchOfEveryRowDoesWhenFilesWereAdded) {
    index::SymbolTable table;
    table.add_file("src/alpha.py", file("alpha", 0, 5), "", {});
    const SymbolSearch built(table);
    index::SymbolTable later = table;
    later.add_file("src/beta.py", file("beta", 1, 3), "", {});
    const SymbolSearch fresh(later);
    const SymbolSearch shared(later, built.shared());
    for (const std::string query : {"how does the beta step run a part", "beta_step1_part2",
                                    "alpha_step", "betta_step1", "part2"}) {
        SCOPED_TRACE(query);
        const auto want = found(fresh, query);
        ASSERT_FALSE(want.empty());
        EXPECT_EQ(found(shared, query), want) << "every score too";
    }
}

TEST(SearchVersions, IndexesOnlyTheRowsASaveAppended) {
    for (const std::uint32_t files : {10U, 400U}) {
        SCOPED_TRACE(files);
        index::SymbolTable table;
        for (std::uint32_t i = 0; i < files; ++i) {
            const auto stem = "file" + std::to_string(i);
            table.add_file("src/" + stem + ".py", file(stem, 0, 5), "", {});
        }
        const SymbolSearch built(table);
        EXPECT_EQ(built.added_rows(), 0U);
        index::SymbolTable later = table;
        later.remove_file("src/file3.py");
        later.add_file("src/file3.py", file("file3", 1, 7), "", {});
        const SymbolSearch shared(later, built.shared());
        EXPECT_EQ(shared.shared(), built.shared());
        EXPECT_EQ(shared.added_rows(), 7U) << "as many in a large table as in a small one";
        // The version after that indexes them again: they are few, and none is lost.
        later.remove_file("src/file4.py");
        EXPECT_EQ(SymbolSearch(later, shared.shared()).added_rows(), 7U);
    }
}

TEST(SearchVersions, StartsOverOnceTooManyRowsWereAppended) {
    index::SymbolTable table;
    table.add_file("src/alpha.py", file("alpha", 0, 5), "", {});
    const SymbolSearch built(table);
    index::SymbolTable later = table;
    const auto many = file("beta", 1, 1024);
    for (std::uint32_t i = 0; i * 1024 <= SymbolSearch::max_added; ++i) {
        later.add_file("src/beta" + std::to_string(i) + ".py", many, "", {});
    }
    const SymbolSearch shared(later, built.shared());
    EXPECT_NE(shared.shared(), built.shared());
    EXPECT_EQ(shared.added_rows(), 0U);
    EXPECT_EQ(shared.exact("alpha_step0_part1").size(), 1U);
}

TEST(SearchVersions, RefusesATableThatTheIndexedOneIsNoPartOf) {
    index::SymbolTable table;
    table.add_file("src/alpha.py", file("alpha", 0, 5), "", {});
    const SymbolSearch built(table);
    const index::SymbolTable other;
    EXPECT_THROW(SymbolSearch(other, built.shared()), ulsp::core::InvariantError);
    EXPECT_THROW(SymbolSearch(other, SymbolSearch::save(table)), ulsp::core::InvariantError);
}

} // namespace
