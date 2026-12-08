// Code pattern → tree-sitter query: exact shape, $X captures (equal names
// must bind equal text), $$$ runs, statement wrappers for languages whose top
// level holds no expressions, and a named error for a pattern that is not code.
#include "engine/index/structural.hpp"

#include <gtest/gtest.h>

#include <stop_token>

namespace {

using ulsp::indexer::PatternError;
using ulsp::indexer::StructuralPattern;

const ulsp::analysis::parse::Language& lang(std::string_view id) {
    const auto* l = ulsp::analysis::parse::LanguageRegistry::builtin().find_by_name(id);
    EXPECT_NE(l, nullptr) << id;
    return *l;
}

std::vector<StructuralPattern::Match> find(std::string_view id, std::string_view pattern,
                                           std::string_view text) {
    const StructuralPattern p(lang(id), pattern);
    return p.find(text, 100, std::stop_token{});
}

TEST(EngineStructural, ExactCallShapeWithACapture) {
    const auto m = find("typescript", "foo($X)", "foo(1);\nfoo(1, 2);\nbar(3);\nfoo(a.b);\n");
    ASSERT_EQ(m.size(), 2U);
    EXPECT_EQ(m[0].start_line, 0U);
    ASSERT_EQ(m[0].bindings.size(), 1U);
    EXPECT_EQ(m[0].bindings[0].name, "X");
    EXPECT_EQ(m[0].bindings[0].text, "1");
    EXPECT_EQ(m[1].bindings[0].text, "a.b");
}

TEST(EngineStructural, RunsMatchAnyNumberOfNodes) {
    EXPECT_EQ(find("typescript", "foo($$$)", "foo();\nfoo(1);\nfoo(1, 2, 3);\nbar();\n").size(),
              3U);
    EXPECT_EQ(find("typescript", "foo($X, $$$REST)", "foo();\nfoo(1);\nfoo(1, 2, 3);\n").size(),
              2U);
}

TEST(EngineStructural, RepeatedMetavariablesMustBindEqualText) {
    const auto m = find("python", "$A == $A", "x == x\nx == y\nf(1) == f(1)\n");
    ASSERT_EQ(m.size(), 2U);
    EXPECT_EQ(m[0].bindings[0].text, "x");
    EXPECT_EQ(m[1].bindings[0].text, "f(1)");
}

TEST(EngineStructural, OperatorsAreLiteral) {
    EXPECT_EQ(find("python", "$A + 1", "x + 1\nx - 1\ny + 2\n").size(), 1U);
}

TEST(EngineStructural, GoStatementsAreWrappedInAFunction) {
    const auto m =
        find("go", "fmt.Println($X)",
             "package main\n\nfunc main() {\n\tfmt.Println(\"hi\")\n\tlog.Println(1)\n}\n");
    ASSERT_EQ(m.size(), 1U);
    EXPECT_EQ(m[0].start_line, 3U);
    EXPECT_EQ(m[0].bindings[0].text, "\"hi\"");
}

TEST(EngineStructural, TheQueryIsShownForDebugging) {
    const StructuralPattern p(lang("typescript"), "foo($X)");
    EXPECT_EQ(p.root_type(), "call_expression");
    EXPECT_NE(p.query_source().find("(#eq? @_c0 \"foo\")"), std::string::npos) << p.query_source();
}

TEST(EngineStructural, APatternThatIsNotCodeIsANamedError) {
    EXPECT_THROW(StructuralPattern(lang("python"), "def ((("), PatternError);
    EXPECT_THROW(StructuralPattern(lang("python"), "   "), PatternError);
}

} // namespace
