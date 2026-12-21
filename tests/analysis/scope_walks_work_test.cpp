// Walks the extractor makes over what a file repeats are made once per scope:
// four times the imports, or the records, is four times the reads of the tree,
// never sixteen. Counted, not timed (tree_reads.hpp): a debug or sanitizer
// build under load says nothing with a clock.
#include "support.hpp"
#include "tree_reads.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

/// Tree steps of extracting `text`, the language already loaded.
std::uint64_t steps(std::string_view language, const std::string& text) {
    (void)test::extract(language, ""); // loads the language and its queries before counting
    test::reset_tree_reads();
    const auto facts = test::extract(language, text);
    EXPECT_FALSE(facts.partial) << language;
    return test::tree_reads().steps();
}

// Imports in one function, no `global`: the body's declarations are read once,
// not once per import (a walk of the body each, minutes in a debug build), and
// the walk up from each import to its function does not come back down along
// the body (parse::ParentCache; 12 s for 6 000).
TEST(ScopeWalksWork, ManyImportsInAPythonFunctionReadItsDeclarationsOnce) {
    const auto text = [](int imports) {
        std::string out = "def setup():\n";
        for (int i = 0; i < imports; ++i) {
            out += "    import m" + std::to_string(i) + "\n";
        }
        return out;
    };
    constexpr int kFew = 1'500;
    const auto few = steps("python", text(kFew));
    const auto many = steps("python", text(4 * kFew));
    EXPECT_LE(many, 5 * few + 100)
        << few << " tree steps at " << kFew << " imports, " << many << " at " << 4 * kFew;
}

// C# records that hand a parameter to one base ask about that base once each,
// not by a walk over every sibling record: that was N^2 visits, 8 000 records
// in 25 s.
TEST(ScopeWalksWork, ManyCSharpRecordsHandingToOneBaseFindItWithoutAWalkEach) {
    const auto text = [](int records) {
        std::string out = "record Base(int Key);\n";
        for (int i = 0; i < records; ++i) {
            out += "record R" + std::to_string(i) + "(int Id) : Base(Id);\n";
        }
        return out;
    };
    constexpr int kFew = 1'000;
    const auto few = steps("csharp", text(kFew));
    const auto many = steps("csharp", text(4 * kFew));
    EXPECT_LE(many, 5 * few + 100)
        << few << " tree steps at " << kFew << " records, " << many << " at " << 4 * kFew;
    const auto facts = test::extract("csharp", text(kFew));
    EXPECT_NE(test::find_def(facts, "R" + std::to_string(kFew - 1) + ".Id"), extract::kNone);
}

} // namespace
