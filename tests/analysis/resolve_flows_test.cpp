// What a value is handed to or kept in says nothing of the value, and the value nothing of a type
// that is written: `log(rows)` with `log(x: any[])` leaves a list of rows. Each is asked where the
// type is used, and in another function that has nothing to do with it.
#include "edge_cases.hpp"
#include "override_edges.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

const std::string kRows = "class Row { run() {} }\nclass Low extends Row { low() {} }\n"
                          "class Other { run() {} }\n"
                          "interface Table { rows: Row[]; name: string }\n"
                          "declare function table(): Table;\nfunction log(x: any[]) {}\n"
                          "function each(x: Row[]) {}\nfunction keep<T>(x: T[]) {}\n";

EdgeCase typescript(const char* what, const std::string& text, const std::string& to = "Row.run",
                    const std::string& expected = "certain") {
    return {what, {{"a.ts", kRows + text}}, "a.ts:go", "a.ts:" + to, expected};
}

class Flows : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Flows, AreNoReasonToForgetAType) {
    const auto& c = GetParam();
    EXPECT_EQ(test::edge(c), c.expected) << test::edges_of(c.files);
}

INSTANTIATE_TEST_SUITE_P(
    OfADeclaredType, Flows,
    ::testing::Values(
        typescript("kept as a list of the class below",
                   "function go() { const all: Low[] = table().rows; all[0].low(); }\n", "Low.low"),
        typescript("what it was read of, elsewhere",
                   "function keeps() { const all: Low[] = table().rows; }\n"
                   "function go() { table().rows[0].run(); }\n"),
        typescript("a parameter that is handed plain objects",
                   "function go(all: Row[]) { log(all); all[0].run(); }\n"
                   "function calls() { const all = [{ run: 1 }]; go(all); }\n"),
        typescript("two functions with one list",
                   "function go(all: Row[] = []) { for (const one of all) one.run(); }\n"
                   "function beside(all: Row[] = []) {}\n"
                   "function calls() { const { rows } = table(); go(rows); beside(rows); }\n"
                   "function more() { const rows = [{ run: 1 }]; beside(rows); }\n")));

INSTANTIATE_TEST_SUITE_P(
    OfAValue, Flows,
    ::testing::Values(
        typescript("handed to what takes anything",
                   "function go() { const all = [new Row()]; log(all); all[0].run(); }\n"),
        typescript("handed to what takes the class above",
                   "function go() { const all = [new Low()]; each(all); all[0].low(); }\n",
                   "Low.low"),
        typescript("handed to what takes any type",
                   "function go() { const all = [new Row()]; keep(all); all[0].run(); }\n"),
        EdgeCase{"a member that another method hands on",
                 {{"a.ts", kRows + "class Page { rows: Row[] = [];\n"
                                   "  show() { log(this.rows); }\n"
                                   "  go() { this.rows[0].run(); } }\n"}},
                 "a.ts:Page.go",
                 "a.ts:Row.run",
                 "certain"},
        // The first of two lists says no more of what it holds than the second.
        EdgeCase{"a member of JavaScript that is given two lists",
                 {{"a.js", "class Row { run() {} }\nclass Other { run() {} }\n"
                           "class Page { constructor() { this.rows = [new Row()]; }\n"
                           "  show() { this.rows = [new Other()]; }\n"
                           "  go() { this.rows[0].run(); } }\n"}},
                 "a.js:Page.go",
                 "a.js:Row.run",
                 "candidate"},
        EdgeCase{"a parameter of JavaScript that is given two lists",
                 {{"a.js", "class Row { run() {} }\nclass Other { run() {} }\n"
                           "function go(rows) { rows[0].run(); }\n"
                           "function one() { go([new Row()]); }\n"
                           "function two() { go([new Other()]); }\n"}},
                 "a.js:go",
                 "a.js:Row.run",
                 "candidate"}));

} // namespace
