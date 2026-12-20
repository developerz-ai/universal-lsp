// What the solver spends grows with the file, not with its square: a waiting
// constraint is retried when what it waits on changes, never on every solve.
// Each top-level function solves once (let-generalization), so a read that
// waits until the end of the file was once retried by every function after it.
#include "support.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <string>

namespace {

using namespace ulsp::analysis;

struct Shape {
    std::string_view language;
    /// Declarations above the functions.
    std::string_view head;
    /// One function; `#` is replaced by its number.
    std::string_view function;
    /// Where a read is typed, in the first function: its type there.
    std::string_view needle;
    std::string_view type;
};

std::string text(const Shape& shape, int functions) {
    std::string out(shape.head);
    for (int i = 0; i < functions; ++i) {
        std::string f(shape.function);
        for (auto at = f.find('#'); at != std::string::npos; at = f.find('#', at)) {
            f.replace(at, 1, std::to_string(i));
        }
        out += f;
    }
    return out;
}

std::uint64_t steps(const Shape& shape, int functions) {
    const auto source = text(shape, functions);
    const auto in = test::infer_text(shape.language, source);
    EXPECT_FALSE(in.types->exhausted()) << shape.language << " at " << functions;
    EXPECT_EQ(test::type_at(in, source, shape.needle), shape.type)
        << shape.language << " at " << functions;
    return in.types->steps();
}

class TypesScaling : public ::testing::TestWithParam<Shape> {};

TEST_P(TypesScaling, StepsGrowLinearlyWithTheFunctions) {
    const auto& shape = GetParam();
    const auto small = steps(shape, 100);
    const auto mid = steps(shape, 200);
    const auto large = steps(shape, 400);
    // Linear is 4x; quadratic was 15x. Some slack for the constant parts.
    EXPECT_LT(large, 6 * small) << shape.language << ": " << small << " " << mid << " " << large;
}

INSTANTIATE_TEST_SUITE_P(Waiting, TypesScaling,
                         ::testing::Values(
                             // A read of an extension member waits until every extension is known:
                             // the end of the file.
                             Shape{.language = "kotlin",
                                   .head = "class Store { fun get(): Store = this }\n"
                                           "fun Store.ext(): Store = this\n",
                                   .function = "fun f#(s: Store) { val x# = s.ext() }\n",
                                   .needle = "x0",
                                   .type = "Store"},
                             // A member no class of the file has: Ruby's classes are open, so the
                             // read waits until the end of the file too.
                             Shape{.language = "ruby",
                                   .head = "class Store\n  def get\n    self\n  end\nend\n",
                                   .function = "def f#\n  x# = Store.new.missing\nend\n",
                                   .needle = "x0",
                                   .type = "<none>"},
                             // TypeScript: the member is never written, so the read never decides.
                             Shape{.language = "typescript",
                                   .head = "class Store { get(): Store { return this; } }\n",
                                   .function = "function f#(s: Store) { const x# = s.missing; }\n",
                                   .needle = "x0",
                                   .type = "<none>"},
                             // A value whose type is not the slot's: a check, unified only if the
                             // two ever share a shape.
                             Shape{.language = "typescript",
                                   .head = "class Store { get(): Store { return this; } }\n"
                                           "class Cache { put(): Cache { return this; } }\n",
                                   .function = "function f#(s: Store) { const x#: Cache = s; }\n",
                                   .needle = "x0",
                                   .type = "Cache"},
                             // Lua: a field no write gives the table, which a later write may add.
                             Shape{.language = "lua",
                                   .head = "local t = {}\n",
                                   .function = "local function f#() local x# = t.missing end\n",
                                   .needle = "x0",
                                   .type = "<none>"}),
                         [](const ::testing::TestParamInfo<Shape>& p) {
                             return std::string(p.param.language) + std::to_string(p.index);
                         });

} // namespace
