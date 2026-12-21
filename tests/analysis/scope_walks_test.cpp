// Walks the extractor makes over what a file nests or repeats: iterative, so a
// deep expression does not overflow a worker's stack. That they are made once
// per scope, so a scope's size times its imports is not their cost, is counted
// in scope_walks_work_test.cpp.
#include "small_stack.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

std::string repeated(std::string_view unit, std::size_t times) {
    std::string out;
    out.reserve(unit.size() * times);
    for (std::size_t i = 0; i < times; ++i) {
        out += unit;
    }
    return out;
}

constexpr std::size_t kDeep = 100'000;

// Where a Python import is visible depends on the `global` and `nonlocal` of the
// function it is in, and that function's body may nest as deep as it likes.
TEST(ScopeWalks, APythonFunctionsDeclarationsAreReadWithoutRecursion) {
    const auto text = "def setup():\n    import a\n    x = " + repeated("(\n", kDeep) + "1" +
                      repeated(")\n", kDeep) + "\n";
    const auto facts = test::extract("python", text);
    ASSERT_EQ(facts.imports.size(), 1U);
    EXPECT_FALSE(facts.imports.visible[0].empty());
}

// A Java switch reads the declared type of what it switches over, spelled with
// as many dots as the file has. tree-sitter's queries are slow on a tree that
// deep, so it is less deep, on a stack a recursive walk of it overflows.
TEST(ScopeWalks, AJavaTypesDottedNameIsReadWithoutRecursion) {
    test::on_a_stack_of(std::size_t{512} * 1024, [] {
        const auto text = "class C { void m() { a" + repeated(".b\n", 10'000) +
                          " n = null;\n switch (n) { case A: break; } } }\n";
        const auto facts = test::extract("java", text);
        EXPECT_NE(facts.defs.size(), 0U);
    });
}

} // namespace
