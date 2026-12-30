// Annotating a file's accesses with their types reads the tree in proportion
// to the file: four times the structs that append to, or set an element of, an
// array property is four times the work, not sixteen. Counted, not timed
// (tree_reads.hpp): a debug or sanitizer build under load says nothing with a clock.
#include "support.hpp"
#include "tree_reads.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace {

using namespace ulsp::analysis;

/// The writes of `name` in `facts`.
std::size_t writes(const extract::FileFacts& facts, std::string_view name) {
    std::size_t n = 0;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        n += facts.refs.context[r] == extract::RefContext::write &&
             facts.str(facts.refs.name[r]) == name;
    }
    return n;
}

// Each `self.lines.append(1)` and `self.lines[0] = 2` asks what follows the
// property: a lookup of that byte from the tree's root passed every earlier
// struct, N^2 steps for N structs. Both stay writes, the last struct's too.
TEST(AnnotateWork, ManySwiftStructsWritingAnArrayCostTheirCount) {
    const auto text = [](int structs) {
        std::string out = "final class Cache {}\n";
        for (int i = 0; i < structs; ++i) {
            out += "struct S" + std::to_string(i) +
                   " {\n  var lines: [Int] = []\n"
                   "  mutating func add() {\n    self.lines.append(1)\n"
                   "    self.lines[0] = 2\n  }\n}\n";
        }
        return out;
    };
    const auto steps = [&](int structs) {
        (void)test::extract("swift", ""); // loads the language and its queries before counting
        test::reset_tree_reads();
        const auto facts = test::extract("swift", text(structs));
        const auto counted = test::tree_reads().steps();
        EXPECT_FALSE(facts.partial);
        EXPECT_EQ(writes(facts, "lines"), static_cast<std::size_t>(2 * structs));
        return counted;
    };
    constexpr int kFew = 500;
    const auto few = steps(kFew);
    const auto many = steps(4 * kFew);
    EXPECT_LE(many, 5 * few + 100)
        << few << " tree steps at " << kFew << " structs, " << many << " at " << 4 * kFew;
}

// What stands behind `this.row` is asked of each file that sets a property to an object of a class
// it declares: an `=`, which no comment starts with. The list of the comments is the whole tree.
TEST(AnnotateWork, APropertyThatIsSetNeedsNoListOfTheComments) {
    std::string rest;
    for (int i = 0; i < 300; ++i) {
        rest += "export function f" + std::to_string(i) + "(a: number) { return g(a, [1, 2]); }\n";
    }
    const auto steps = [&](const std::string& behind) {
        const auto text = "class Row {}\nclass Desk {\n  row: Row;\n  set() { this.row" + behind +
                          " = new Row(); }\n}\n" + rest;
        (void)test::extract("typescript", ""); // loads the language and its queries before counting
        test::reset_tree_reads();
        const auto facts = test::extract("typescript", text);
        const auto counted = test::tree_reads().steps();
        EXPECT_FALSE(facts.partial);
        EXPECT_EQ(writes(facts, "row"), 1U);
        return counted;
    };
    constexpr std::uint64_t kNodes = 300 * 20; // fewer than the text has
    EXPECT_GE(steps(" /* its own */"), steps("") + kNodes);
}

} // namespace
