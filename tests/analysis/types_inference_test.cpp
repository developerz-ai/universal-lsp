// A pathological expression must not overflow the stack: the expression walk
// has its own depth cap so deeply nested calls degrade to unknown, never crash.
#include "types/support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

TEST(TypesInference, DeepNestedLuaCallsAreCutOffInsteadOfOverflowing) {
    constexpr int kDepth = 300;
    std::string text = "local x = ";
    for (int i = 0; i < kDepth; ++i) {
        text += "f(";
    }
    text += "1";
    for (int i = 0; i < kDepth; ++i) {
        text += ")";
    }
    text += "\n";

    const auto in = test::infer_text("lua", text);
    EXPECT_FALSE(in.types->exhausted());
    EXPECT_EQ(test::type_at(in, text, "x ="), "<none>");
}

} // namespace
