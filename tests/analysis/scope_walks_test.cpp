// Walks the extractor makes over what a file nests or repeats: iterative, so a
// deep expression does not overflow a worker's stack, and once per scope, so a
// scope's size times its imports is not their cost.
#include "small_stack.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <ctime>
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

// 6 000 imports in one function, no `global`: the body's declarations are read
// once, not once per import (a walk of the body each, minutes in a debug build),
// and the walk up from each import to its function does not come back down
// along the body (parse::ParentCache; 12 s). Linear, it is a fraction of a second.
TEST(ScopeWalks, ManyImportsInAPythonFunctionReadItsDeclarationsOnce) {
    std::string text = "def setup():\n";
    for (int i = 0; i < 6'000; ++i) {
        text += "    import m" + std::to_string(i) + "\n";
    }
    const auto start = std::chrono::steady_clock::now();
    const auto facts = test::extract("python", text);
    const auto took = std::chrono::steady_clock::now() - start;
    EXPECT_EQ(facts.imports.size(), 6'000U);
    EXPECT_LT(took, std::chrono::seconds{5});
}

// C# records that hand a parameter to one base ask about that base once each,
// not by a walk over every sibling record: that was N^2 visits, 8 000 records
// in 25 s. Four times the records cost four times the CPU, not sixteen (the
// least of two runs, as wall time under a loaded machine says nothing).
TEST(ScopeWalks, ManyCSharpRecordsHandingToOneBaseFindItWithoutAWalkEach) {
    const auto seconds = [](int records) {
        std::string text = "record Base(int Key);\n";
        for (int i = 0; i < records; ++i) {
            text += "record R" + std::to_string(i) + "(int Id) : Base(Id);\n";
        }
        double least = 1e9;
        for (int run = 0; run < 2; ++run) {
            const auto begin = std::clock();
            const auto facts = test::extract("csharp", text);
            least = std::min(least, static_cast<double>(std::clock() - begin) / CLOCKS_PER_SEC);
            EXPECT_NE(test::find_def(facts, "R" + std::to_string(records - 1) + ".Id"),
                      extract::kNone);
        }
        return least;
    };
    const auto few = seconds(1'000);
    EXPECT_LT(seconds(4'000) / few, 9) << few;
}

} // namespace
