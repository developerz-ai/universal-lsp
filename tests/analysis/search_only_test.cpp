// A search of some rows only (SearchOptions::only): it chooses among everything that
// matches. The lists of candidates are cut short for speed, in row order or by a score
// nothing of the choice went into, and a filter over what is left finds too little.
#include "analysis/search/symbol_search.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;

void add(index::SymbolTable& table, const std::string& path, const std::string& text) {
    table.add_file(path, test::extract("python", text), text, {});
}

std::vector<std::string> names(const index::SymbolTable& table,
                               const std::vector<search::Hit>& hits) {
    std::vector<std::string> out;
    for (const auto& hit : hits) {
        out.emplace_back(table.name(hit.row));
    }
    std::ranges::sort(out);
    return out;
}

TEST(SearchOnly, EveryNameThatMatchesIsLookedAt) {
    index::SymbolTable table;
    for (int file = 0; file < 60; ++file) {
        std::string text;
        for (int i = 0; i < 100; ++i) {
            text += "def load_" + std::to_string(file * 100 + i) + "():\n    pass\n\n";
        }
        add(table, "a/f" + std::to_string(file) + ".py", text);
    }
    add(table, "z/last.py",
        "def load_late():\n    pass\n\nclass Loader:\n    pass\n\ndef reload():\n    pass\n");
    const search::SymbolSearch search(table);
    const auto found = [&](const std::string& query, auto&& only) {
        return search.search(query, {.limit = table.size(), .focus_path = {}, .only = only});
    };
    const auto in_z = [&](index::Row r) { return table.path(r).starts_with("z/"); };
    EXPECT_EQ(names(table, found("load", in_z)),
              (std::vector<std::string>{"Loader", "load_late", "reload"}));
    EXPECT_EQ(names(table, found("load",
                                 [&](index::Row r) {
                                     return in_z(r) && table.kind[r] == graph::NodeKind::class_;
                                 })),
              std::vector<std::string>{"Loader"});
    EXPECT_EQ(found("load", [](index::Row) { return true; }).size(), 6003U) << "the true total";
    EXPECT_TRUE(found("load", [](index::Row) { return false; }).empty());
    EXPECT_TRUE(found("reload", [&](index::Row r) { return !in_z(r); }).empty())
        << "a name that stands elsewhere is no typo of what is here";
}

TEST(SearchOnly, TheBestByTextAreThoseOfTheRowsAskedFor) {
    index::SymbolTable table;
    const auto documented = [](const std::string& name) {
        return "def " + name + "():\n    \"\"\"certificate pinning\"\"\"\n\n";
    };
    add(table, "z/one.py", documented("fn_x"));
    std::string text;
    for (int i = 0; i < 300; ++i) {
        text += documented("fn_" + std::to_string(i));
    }
    add(table, "a/many.py", text);
    // A term that most rows have counts for nothing: as many without it.
    std::string rest;
    for (int i = 0; i < 400; ++i) {
        rest += "def other_" + std::to_string(i) + "():\n    pass\n\n";
    }
    add(table, "c/rest.py", rest);
    const search::SymbolSearch search(table);
    const auto hits = search.search(
        "certificate pinning", {.limit = table.size(), .focus_path = {}, .only = [&](index::Row r) {
                                    return table.path(r).starts_with("z/");
                                }});
    EXPECT_EQ(names(table, hits), std::vector<std::string>{"fn_x"});
}

} // namespace
