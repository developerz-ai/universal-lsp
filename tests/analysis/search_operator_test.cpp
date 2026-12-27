// A search for an operator, a conversion or a destructor as a person types it. The index keys a
// name by its letters and digits, and most operators have none of their own.
#include "analysis/search/query_parse.hpp"
#include "analysis/search/symbol_search.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

class SearchOperator : public testing::Test {
protected:
    SearchOperator() {
        add("cpp", "till.hpp",
            "namespace shop {\nstruct Till {\n  ~Till() {}\n  int operator[](int i) { return i; }\n"
            "  bool operator==(int) const { return true; }\n"
            "  bool operator!=(int) const { return true; }\n"
            "  explicit operator bool() const { return true; }\n"
            "  operator std::string() const { return {}; }\n  void open() {}\n};\n"
            "struct Drawer {\n  ~Drawer() {}\n  int operator[](int i) { return i; }\n};\n}\n");
        add("cpp", "words.cpp",
            "int operator_count() { return 1; }\nint precedence() { return 1; }\n");
        add("dart", "row.dart", "class Row {\n  bool operator ==(Object o) => true;\n}\n");
    }

    void add(const std::string& language, const std::string& path, const std::string& text) {
        table.add_file(path, test::extract(language, text), text);
    }

    /// The qualified names of what `query` finds, best first.
    std::vector<std::string> found(const std::string& query) const {
        const search::SymbolSearch search(table);
        std::vector<std::string> out;
        for (const auto& hit : search.search(query, {.limit = 20, .focus_path = {}, .only = {}})) {
            out.emplace_back(table.qualified_name(hit.row));
        }
        return out;
    }

    std::string first(const std::string& query) const {
        const auto all = found(query);
        return all.empty() ? "" : all.front();
    }

    index::SymbolTable table;
};

TEST_F(SearchOperator, IsFoundByWhatAPersonTypes) {
    EXPECT_EQ(first("Till::operator[]"), "shop::Till::operator[]");
    EXPECT_EQ(first("shop::Drawer::operator []"), "shop::Drawer::operator[]");
    EXPECT_EQ(first("operator!="), "shop::Till::operator!=");
    EXPECT_EQ(first("operator bool"), "shop::Till::operator bool");
    EXPECT_EQ(first("Till::operator std::string"), "shop::Till::operator std::string");
    EXPECT_EQ(first("~Till"), "shop::Till::~Till");
    EXPECT_EQ(first("Till::~Till"), "shop::Till::~Till");
}

TEST_F(SearchOperator, OneOperatorIsNoOther) {
    EXPECT_EQ(found("operator[]"),
              (std::vector<std::string>{"shop::Till::operator[]", "shop::Drawer::operator[]"}));
    EXPECT_EQ(found("operator!="), std::vector<std::string>{"shop::Till::operator!="});
    const auto other = search::SymbolSearch(table).unknown(search::parse_query("operator<<"));
    EXPECT_EQ(other.words, std::vector<std::string>{"operator<<"}) << "the answer says so";
}

/// Dart's is named `==`; a person writes it either way.
TEST_F(SearchOperator, TheSignAloneIsOneToo) {
    EXPECT_EQ(found("==").size(), 2U);
    EXPECT_EQ(found("operator==").size(), 2U);
    EXPECT_EQ(first("Row.=="), "Row.==");
}

/// The words around an operator still count, and English is no conversion.
TEST_F(SearchOperator, TheRestOfTheQuestionIsReadAsBefore) {
    EXPECT_EQ(first("operator precedence"), "precedence");
    EXPECT_EQ(first("operator_count"), "operator_count");
    EXPECT_EQ(first("where does Drawer operator[] look"), "shop::Drawer::operator[]");
}

} // namespace
