// The table the build makes of the official queries' analyses (analysis/parse/analyzed_queries.hpp)
// against what a process compiles. A query it lacks answers the same and costs its analysis in
// every process; language_load_steps_test.cpp bounds what all of a language's cost together, where
// a small one is lost.
#include "analysis/official_languages.hpp"
#include "analysis/parse/analyzed_queries.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/leading_runs.hpp"
#include "engine/core/hash.hpp"
#include "parse/extraction_text.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

TEST(AnalyzedQueries, HoldEveryTextAProcessCompilesForAnOfficialLanguage) {
    ASSERT_FALSE(official_rows().empty());
    std::size_t compiled = 0;
    for (const auto& row : official_rows()) {
        const Language language(row);
        const auto* grammar = language.ts_language();
        // Every member by its name: a query that somebody adds to either stops this from compiling
        // until it is among the texts below.
        const auto& [tags, facts, locals, injections, highlights] = language.sources();
        const auto [anywhere, facts_at, own_at, rooted, rooted_facts_at, routes, route_text] =
            extraction_text(grammar, tags, facts, row.id);
        for (const auto& [what, text] :
             {std::pair<std::string_view, std::string_view>{"extraction", anywhere},
              {"extraction at the root", rooted},
              {"routes", routes},
              {"locals", locals},
              {"injections", injections},
              {"highlights", highlights}}) {
            if (text.empty()) {
                continue; // none of the language's is compiled for it
            }
            ++compiled;
            const auto hash = core::hash64(lift_leading_runs(text, grammar).text);
            EXPECT_EQ(std::ranges::count_if(analyzed_queries(),
                                            [&row, hash](const AnalyzedQuery& query) {
                                                return query.grammar == row.id &&
                                                       query.text == hash;
                                            }),
                      1)
                << row.id << ": " << what
                << "\nThe build analyzes what analysis/src/grammars/analyze_queries_main.cpp lists";
        }
    }
    EXPECT_LE(analyzed_queries().size(), compiled) << "the build analyzes what nothing compiles";
}

} // namespace
} // namespace ulsp::analysis::parse
