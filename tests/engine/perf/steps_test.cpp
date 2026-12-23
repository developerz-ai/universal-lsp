// What must grow with its input and no faster, counted in steps (steps.hpp).
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "engine/index/symbol_diff.hpp"
#include "engine/lsp/highlight.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace ulsp::test {
namespace {

// Pairing removed definitions with added ones is a hash join. What it pairs: def_shape_test.cpp.
TEST(EngineSteps, PairingRenamesIsLinear) {
    const auto cost = [](int renames) {
        std::vector<indexer::SymbolDelta> deltas;
        for (std::size_t i = 0; i < 2 * static_cast<std::size_t>(renames); ++i) {
            indexer::SymbolDelta d;
            d.kind = "function";
            d.name = (i % 2 == 0 ? "old" : "new") + std::to_string(i / 2);
            auto& side = i % 2 == 0 ? d.before : d.after;
            side.emplace();
            side->body = i;
            side->shape = i / 2 + 1;
            deltas.push_back(std::move(d));
        }
        std::size_t paired = 0;
        const auto taken = steps_of([&] { paired = indexer::pair_moves(deltas).size(); });
        EXPECT_EQ(paired, static_cast<std::size_t>(renames));
        return taken;
    };
    EXPECT_LE(growth(cost, 250), linear);
}

// The colours of a range still take one read of the whole file: the locals query (a name in the
// range may be declared anywhere in a scope around it) and the injections scan (a combined
// injection's ranges span the file). Once over, and no more: a walk per scope would be the file's
// square (docs/analysis/known-limits.md).
TEST(EngineSteps, ARangeOfALongFileCostsOneReadOfTheFile) {
    const auto& ruby = *analysis::parse::LanguageRegistry::builtin().find("ruby");
    const auto cost = [&](int methods) {
        std::string source;
        for (int i = 0; i < methods; ++i) {
            source += "def total(items)\n  sum = items\n  \"a#{sum}b\"\nend\n";
        }
        const auto tree = analysis::parse::parse({.language = ruby.ts_language(),
                                                  .bytes = source,
                                                  .old_tree = nullptr,
                                                  .included_ranges = {}},
                                                 {});
        const lsp::HighlightRequest range{.language = &ruby,
                                          .registry = &analysis::parse::LanguageRegistry::builtin(),
                                          .root = ts_tree_root_node(tree.value().get()),
                                          .source = source,
                                          .from = 2'000,
                                          .to = 2'200,
                                          .stop = {},
                                          .scan = nullptr};
        return steps_of([&] { EXPECT_FALSE(lsp::highlight(range).empty()); });
    };
    (void)cost(50); // compiles the queries
    EXPECT_LE(growth(cost, 150), linear);
}

} // namespace
} // namespace ulsp::test
