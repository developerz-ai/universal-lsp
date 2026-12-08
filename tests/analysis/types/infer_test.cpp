// Inference end to end on small sources: what is known, and — the rule
// that outranks coverage — what must stay unknown (spec §6.1).
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

TEST(TypesInfer, AnExhaustedBudgetAnswersNothing) {
    const std::string text = "const a = 1;\nconst b = a;\nconst c = b;\n";
    const auto in = test::infer_text("typescript", text, 2);
    EXPECT_TRUE(in.types->exhausted());
    EXPECT_EQ(test::type_at(in, text, "c ="), "<none>");
    EXPECT_TRUE(in.types->hints(0, static_cast<std::uint32_t>(text.size())).empty());
    EXPECT_EQ(in.types->dump(text), "types typescript exhausted\n");
}

TEST(TypesInfer, TheTreeWalkSpendsTheBudgetToo) {
    // A big file with almost no constraints: the walk itself is what the
    // budget must bound (fuzz_types once ran an hour on a large input).
    std::string text;
    for (int i = 0; i < 20000; ++i) {
        text += "f(a.b[c], { d: e }, g => g);\n";
    }
    const auto in = test::infer_text("typescript", text, 1000);
    EXPECT_TRUE(in.types->exhausted());
    EXPECT_LE(in.types->steps(), 1001U);
}

TEST(TypesInfer, ALoopVariableNeverReadsAnOuterOne) {
    const std::string text = "const x = 1;\n"
                             "for (const x of items) {\n"
                             "  x.go();\n"
                             "}\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "x = 1"), "number");
    EXPECT_EQ(test::type_at(in, text, "x.go"), "<none>");
}

TEST(TypesInfer, ABareArrowParameterNeverReadsAnOuterOne) {
    const std::string text = "const v = 'outer';\n"
                             "const f = v => v.length;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "v.length"), "<none>");
}

TEST(TypesInfer, GenericsAreUnknownNotGuessed) {
    const std::string text = "function first<T>(xs: T[]): T { return xs[0]; }\n"
                             "const got = first([new Date()]);\n"
                             "class T {}\n";
    const auto in = test::infer_text("typescript", text);
    // `T` the type parameter is not the class `T` declared later.
    EXPECT_EQ(test::type_at(in, text, "got"), "<none>");
}

TEST(TypesInfer, AnnotationsWinOverValues) {
    const std::string text = "class Base {}\nclass Sub extends Base {}\n"
                             "const b: Base = new Sub();\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "b:"), "Base");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesInfer, InheritedMembersAreFoundThroughBases) {
    const std::string text = "class Base { size(): number { return 1; } }\n"
                             "class Sub extends Base {}\n"
                             "const n = new Sub().size();\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "n ="), "number");
}

TEST(TypesInfer, AnInheritanceCycleIsBoundedNotAHang) {
    const std::string text = "class A extends B {}\nclass B extends A {}\n"
                             "const x = new A().missing;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_FALSE(in.types->exhausted());
    EXPECT_EQ(test::type_at(in, text, "x ="), "<none>");
}

TEST(TypesInfer, LuaLetPolymorphismTypesEachUseApart) {
    const std::string text = "local function id(x) return x end\n"
                             "local n = id(1)\n"
                             "local s = id('s')\n";
    const auto in = test::infer_text("lua", text);
    EXPECT_EQ(test::type_at(in, text, "n ="), "number");
    EXPECT_EQ(test::type_at(in, text, "s ="), "string");
}

TEST(TypesInfer, LuaReassignmentToAnotherTypeIsUnknown) {
    const std::string text = "local v = 1\nv = 'two'\nlocal w = v\n";
    const auto in = test::infer_text("lua", text);
    EXPECT_EQ(test::type_at(in, text, "w ="), "<none>");
    EXPECT_EQ(in.types->error_count(), 1U);
}

TEST(TypesInfer, HoverExplainsWithProvenance) {
    const std::string text = "local t = { n = 1 }\nlocal k = t.n\n";
    const auto in = test::infer_text("lua", text);
    const auto at = in.types->at(static_cast<std::uint32_t>(text.find("k =")));
    ASSERT_TRUE(at.has_value());
    EXPECT_EQ(at->type, "number");
    ASSERT_GE(at->why.size(), 2U);
    EXPECT_EQ(at->why.front().detail, "binding");
    EXPECT_EQ(at->why.front().where.line, 1U);
}

TEST(TypesInfer, TwoEmptyObjectLiteralsAfterAFunctionTypeCheck) {
    // Hash-consing the second `{}` reads the first one's labels; that range
    // once started past the label store (engine_lsp_latency_test abort).
    const std::string text = "function f(x: number): number { return x; }\n"
                             "const a = {};\n"
                             "const b = {};\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "a ="), test::type_at(in, text, "b ="));
}

TEST(TypesInfer, DeepNestingDegradesInsteadOfOverflowing) {
    std::string text = "const x = ";
    for (int i = 0; i < 5000; ++i) {
        text += "(";
    }
    text += "1";
    for (int i = 0; i < 5000; ++i) {
        text += ")";
    }
    text += ";\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "x ="), "<none>");
}

} // namespace
