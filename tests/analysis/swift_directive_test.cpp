// Ordinary Swift source at the compiler-directive boundary: the pinned scanner
// read past its short directive keywords on these inputs (ASan global-buffer-
// overflow in find_possible_compiler_directive). Extraction must return with
// well-formed facts; fuzz_extract's "y#if" seed is one of these cases.
#include "facts_invariants.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <array>
#include <string_view>

namespace {

using namespace ulsp::analysis;

TEST(SwiftDirective, BoundariesAndPartialFormsExtract) {
    constexpr std::array<std::string_view, 11> kSources{
        "#if",     // EOF straight after the keyword: the crash artifact's text.
        "#elseif", // EOF after a longer keyword.
        "#endif",
        "#i",                    // Prefix of a keyword, then EOF.
        "#if\n",                 // Keyword followed by a line ending.
        "#ifX",                  // Keyword followed immediately by an identifier.
        "#if ",                  // Keyword followed by a space, then EOF.
        "#if x",                 // Keyword followed by a space and an identifier.
        "#if flag\nlet y = 1\n", // A directive with its condition and a following line.
        "y#if",                  // The fuzz artifact's bytes after the language selector.
        "y#if\nlet x = 1\n",
    };
    for (const std::string_view text : kSources) {
        SCOPED_TRACE(text);
        const auto facts = test::extract("swift", text);
        test::expect_well_formed(facts, text);
    }
}

} // namespace
