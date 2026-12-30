// What the first file of a language costs a process, in steps (steps.hpp): its queries are
// read, not analyzed. The build did that (analysis/parse/analyzed_queries.hpp). A query the
// build does not see answers the same, a hundred times as late. That each is in the table is
// query_analysis/analyzed_queries_test.cpp's to say; this, that a process uses what is there.
#include "analysis/official_languages.hpp"
#include "analysis/parse/language_registry.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

namespace ulsp::analysis {
namespace {

TEST(LanguageLoadSteps, NoOfficialQueryIsAnalyzedInAProcess) {
    ASSERT_FALSE(official_rows().empty());
    for (const auto& row : official_rows()) {
        SCOPED_TRACE(std::string(row.id));
        const parse::Language language(row);
        const auto& text = language.sources();
        const auto bytes = text.tags.size() + text.facts.size() + 2 * text.locals.size() +
                           text.injections.size() + text.highlights.size();
        const auto steps = test::steps_of([&] {
            const auto queries = language.queries();
            if (queries.has_routes()) {
                (void)queries.routes();
            }
            (void)language.highlights();
            (void)language.names_query();
        });
        // Up to 333 a byte as they are read, with gcc. Analyzed, 1,000 to 68,000, but for the few
        // grammars so small (JSON, HTML) that it takes no time either.
        EXPECT_GT(steps, bytes) << "nothing was counted";
        EXPECT_LT(steps, 500 * bytes);
    }
}

} // namespace
} // namespace ulsp::analysis
