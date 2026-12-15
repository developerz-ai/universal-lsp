// Regressions for the type walk's recursion bound. A deep call chain used to
// exhaust the stack on Windows (1 MiB worker stack); the bound makes every
// deeper subtree unknown instead.
#include "types/support.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

TEST(TypesInference, DeepNestedLuaCallsAreCutOffInsteadOfOverflowing) {
    // `f(f(f(...)))` takes two recursive frames per call in Generator::expr and
    // Generator::call. At kMaxNodeDepth = 200 the unrepaired walk used ~400
    // frames with heap vectors in them and segfaulted at depth ~110 on a
    // 1 MiB stack; 300 nested calls still cross that bound on every platform.
    constexpr int kCalls = 300;
    std::string text = "local x = ";
    for (int i = 0; i < kCalls; ++i) {
        text += "f(";
    }
    text += "1";
    for (int i = 0; i < kCalls; ++i) {
        text += ")";
    }
    text += "\n";

    // No crash is the assertion: before the bound was lowered this killed the
    // process outright. The result past the cutoff must be unknown, never a
    // guessed type from an unfinished subtree.
    const auto in = test::infer_text("lua", text);
    EXPECT_FALSE(in.types->exhausted());
    EXPECT_EQ(test::type_at(in, text, "x ="), "<none>");
}

} // namespace
