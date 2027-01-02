// SQL: what a statement names beside what it defines: the type that a function gives or takes, the
// table and the function of a trigger, the table of a foreign key.
#include "analysis/extract/vocabulary.hpp"
#include "edge_cases.hpp"
#include "support.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;
using Names = std::vector<std::string>;

Names definitions(const std::string& source) {
    const auto f = test::extract("sql", source);
    Names out;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        out.push_back(std::string(extract::to_string(f.defs.kind[d])) + " " +
                      std::string(f.str(f.defs.qualified_name[d])));
    }
    return out;
}

/// The type that a function RETURNS was a function too, so no use of that type or table was
/// certain.
TEST(SqlNames, AFunctionIsNotWhatItReturns) {
    for (const std::string gives : {"int", "till", "SETOF shop.till", "trigger"}) {
        for (const std::string head : {"open(a int)", "shop.open()", "open /* one */ ()"}) {
            EXPECT_EQ(definitions("CREATE FUNCTION " + head + " RETURNS " + gives +
                                  " AS $$ SELECT 1 $$ LANGUAGE sql;\n"),
                      Names{"function open"})
                << head << " gives " << gives;
        }
    }
}

class SqlUses : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(SqlUses, HaveTheirEdge) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase use(const char* what, const std::string& statement, const std::string& from,
             const std::string& to) {
    return {what,
            {{"shop.sql",
              "CREATE TABLE till (id int, side int);\nCREATE TYPE mood AS ENUM ('open', 'shut');\n"
              "CREATE FUNCTION count_tills() RETURNS trigger AS $$ SELECT 1 $$ LANGUAGE sql;\n" +
                  statement + ";\n"}},
            "shop.sql" + from,
            "shop.sql:" + to,
            "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    OfATypeOrATable, SqlUses,
    ::testing::Values(
        use("what a function takes", "CREATE FUNCTION f(m mood) RETURNS int AS $$ SELECT 1 $$",
            ":f", "mood"),
        use("what it gives", "CREATE FUNCTION f() RETURNS mood AS $$ SELECT 1 $$", ":f", "mood"),
        use("rows that it gives", "CREATE FUNCTION f() RETURNS SETOF till AS $$ SELECT 1 $$", ":f",
            "till"),
        use("a cast", "CREATE VIEW v AS SELECT CAST('open' AS mood)", ":v", "mood"),
        use("a cast by two colons", "CREATE VIEW v AS SELECT 'open'::mood", ":v", "mood"),
        use("a column's new type", "ALTER TABLE till ALTER COLUMN side TYPE mood", "", "mood"),
        use("the table of a foreign key",
            "CREATE TABLE row (t int, FOREIGN KEY (t) REFERENCES till (id))", ":row", "till"),
        use("the table of a trigger",
            "CREATE TRIGGER t AFTER INSERT ON till FOR EACH ROW EXECUTE FUNCTION count_tills()", "",
            "till"),
        use("the function of a trigger",
            "CREATE TRIGGER t AFTER INSERT ON till FOR EACH ROW EXECUTE PROCEDURE count_tills()",
            "", "count_tills")));

} // namespace
