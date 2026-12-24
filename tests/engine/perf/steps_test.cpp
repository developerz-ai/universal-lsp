// What must grow with its input and no faster, counted in steps (steps.hpp).
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "engine/index/symbol_diff.hpp"
#include "engine/lsp/highlight.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <string_view>
#include <utility>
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

// The embedded languages of a file are parsed once a version too, nested ones included: a
// second range costs what it shows, whatever is embedded around it (#373).
TEST(EngineSteps, ASecondRangeCostsNothingOfTheEmbeddedTextAroundIt) {
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    const auto repeated = [](int times, std::string_view text) {
        std::string out;
        for (int i = 0; i < times; ++i) {
            out += text;
        }
        return out;
    };
    const auto script = [&](int n) {
        return "<script>\n" + repeated(n, "function f(a) { return a + 1; }\n") + "</script>\n";
    };
    const auto fence = [&](int n) {
        return "# T\n\n```python\n" + repeated(n, "def f(a):\n    return a + 1\n") + "```\n";
    };
    const auto nested = [&](int n) { // ERB -> HTML -> JavaScript
        return "<% b = 2 %>\n" + script(n);
    };
    const std::vector<std::pair<std::string_view, std::function<std::string(int)>>> files{
        {"html", script}, {"markdown", fence}, {"erb", nested}};
    for (const auto& [id, text] : files) {
        SCOPED_TRACE(id);
        const auto& language = *registry.find(id);
        const auto cost = [&](int n) {
            const std::string source = text(n);
            const auto tree = analysis::parse::parse({.language = language.ts_language(),
                                                      .bytes = source,
                                                      .old_tree = nullptr,
                                                      .included_ranges = {}},
                                                     {});
            const lsp::HighlightScan kept;
            lsp::HighlightRequest range{.language = &language,
                                        .registry = &registry,
                                        .root = ts_tree_root_node(tree.value().get()),
                                        .source = source,
                                        .from = 1'000,
                                        .to = 1'200,
                                        .stop = {},
                                        .scan = &kept};
            const auto first = steps_of([&] { EXPECT_FALSE(lsp::highlight(range).empty()); });
            range.from = 2'000;
            range.to = 2'200;
            const auto second = steps_of([&] { EXPECT_FALSE(lsp::highlight(range).empty()); });
            EXPECT_LT(second * 5, first) << "the first one parsed it";
            return second;
        };
        EXPECT_LE(growth(cost, 150), 2);
    }
}

} // namespace
} // namespace ulsp::test
