// What the type walk costs grows with the text, not with its square: four
// times the children of a node, or four times the nesting, is four times the
// work. Counted, not timed (tree_reads.hpp, allocations.hpp): processor time
// under load and a sanitizer build crossed any ratio a test could hold.
#include "../allocations.hpp"
#include "../tree_reads.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

struct Work {
    std::uint64_t tree_steps = 0;
    std::uint64_t solver_steps = 0;
    std::uint64_t bytes = 0; // allocated, freed or not
};

Work work(std::string_view language, const std::string& text) {
    (void)test::infer_text(language, ""); // the language and its rules load before counting
    test::reset_tree_reads();
    test::reset_allocated_bytes();
    const auto in = test::infer_text(language, text);
    const auto bytes = test::allocated_bytes();
    EXPECT_FALSE(in.types->exhausted()) << language;
    return {.tree_steps = test::tree_reads().steps(),
            .solver_steps = in.types->steps(),
            .bytes = bytes};
}

struct Wide {
    std::string_view language, head, each, tail;
};

std::string text(const Wide& wide, std::size_t children) {
    std::string out(wide.head);
    for (std::size_t i = 0; i < children; ++i) {
        out += wide.each;
    }
    out += wide.tail;
    return out;
}

TEST(TypesWork, AWideNodeIsReadOncePerChild) {
    const Wide cases[] = {
        {"kotlin", "fun f(", "a: Int = 1, ", "b: Int) {}\n"},
        {"kotlin", "fun f(k: Int) { val x = when (k) {\n", "1 -> 2\n", "else -> 3 } }\n"},
        {"php", "<?php $x = match ($k) { ", "1 => 2, ", "default => 3 };\n"},
        {"ruby", "def f(k)\n  case k\n", "  when 1 then 2\n", "  end\nend\n"},
    };
    constexpr std::size_t kFew = 1500;
    for (const auto& wide : cases) {
        const auto few = work(wide.language, text(wide, kFew));
        const auto many = work(wide.language, text(wide, 4 * kFew));
        const auto what = std::string(wide.language) + " " + std::string(wide.each);
        // Linear: four times the children, four times the work, and some to spare.
        EXPECT_LE(many.tree_steps, 5 * few.tree_steps + 100)
            << what << ": " << few.tree_steps << " tree steps at " << kFew << " children, "
            << many.tree_steps << " at " << 4 * kFew;
        EXPECT_LE(many.solver_steps, 5 * few.solver_steps + 100)
            << what << ": " << few.solver_steps << " solver steps at " << kFew << " children, "
            << many.solver_steps << " at " << 4 * kFew;
    }
}

// The class of the parameter keeps the type each overload gives it. A join of two classes
// met every shape of both again, against all the others, and spent no step on it.
TEST(TypesWork, AParameterOfManyTypesMeetsEachOnce) {
    const auto overloads = [](std::size_t times) {
        std::string text;
        for (std::size_t i = 0; i < times; ++i) {
            text += "function f(a: A" + std::to_string(i) + "): void;\n";
        }
        return text + "function f(a) {}\n";
    };
    constexpr std::size_t kFew = 500;
    const auto few = work("typescript", overloads(kFew));
    const auto many = work("typescript", overloads(4 * kFew));
    EXPECT_LE(many.solver_steps, 5 * few.solver_steps + 100)
        << few.solver_steps << " solver steps at " << kFew << " overloads, " << many.solver_steps
        << " at " << 4 * kFew;
}

// Each object a call is given asks which parameter takes it (Expected::taken_by). Counted from
// the first argument every time, a file of 20,000 rows was 200 million steps.
TEST(TypesWork, AnArgumentKnowsItsPlace) {
    const auto steps = [](std::size_t objects) {
        std::string text = "seed(";
        for (std::size_t i = 0; i < objects; ++i) {
            text += "{ id: 1 }, ";
        }
        text += "0);\n";
        const auto& language = test::language("typescript");
        const auto tree = parse::parse({.language = language.ts_language(),
                                        .bytes = text,
                                        .old_tree = nullptr,
                                        .included_ranges = {}},
                                       {})
                              .value();
        const parse::ParentCache parents; // as during an extraction
        test::reset_tree_reads();
        const auto found =
            types::infer(*types::builtin_rule_index("typescript"), ts_tree_root_node(tree.get()),
                         text, {.budget = types::kDefaultBudget, .stop = {}});
        EXPECT_FALSE(found->exhausted());
        return test::tree_reads().steps();
    };
    constexpr std::size_t kFew = 1000;
    const auto few = steps(kFew);
    const auto many = steps(4 * kFew);
    EXPECT_LE(many, 5 * few + 100)
        << few << " tree steps at " << kFew << " objects, " << many << " at " << 4 * kFew;
}

TEST(TypesWork, TypesInTypesCostNoMoreThanTheWalk) {
    // The path of each held all before it: 20,000 of them were 600 MB of names.
    // Below the walk's depth limit nothing more is read (12,000 deep costs what 3,000 does).
    const auto nested = [](std::size_t times) {
        std::string text;
        for (std::size_t i = 0; i < times; ++i) {
            text += "class A\n";
        }
        for (std::size_t i = 0; i < times; ++i) {
            text += "end\n";
        }
        return text;
    };
    constexpr std::size_t kFew = 3000;
    const auto few = work("ruby", nested(kFew));
    const auto many = work("ruby", nested(4 * kFew));
    EXPECT_LE(many.bytes, 5 * few.bytes) << few.bytes << " bytes at " << kFew << " classes deep, "
                                         << many.bytes << " at " << 4 * kFew;
    EXPECT_LE(many.tree_steps, 5 * few.tree_steps + 100)
        << few.tree_steps << " tree steps at " << kFew << " classes deep, " << many.tree_steps
        << " at " << 4 * kFew;
}

} // namespace
