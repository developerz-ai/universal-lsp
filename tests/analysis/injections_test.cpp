// Embedded languages: regions are found by the host's injections query and
// extracted with the guest language, at host-file offsets.
#include "analysis/extract/facts_dump.hpp"
#include "analysis/extract/symbol_key.hpp"
#include "analysis/parse/injections.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

constexpr std::string_view kMarkdown = "# Title\n"
                                       "\n"
                                       "```python\n"
                                       "def hello():\n"
                                       "    print('x')\n"
                                       "```\n"
                                       "\n"
                                       "```nosuchlang\n"
                                       "whatever\n"
                                       "```\n";

TEST(Injections, FindsFencedCodeRegionsWithTheirLanguage) {
    const auto& md = test::language("markdown");
    auto tree = parse::parse({.language = md.ts_language(),
                              .bytes = kMarkdown,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {});
    ASSERT_TRUE(tree.has_value());
    const auto scan = parse::find_injections(*md.queries().injections(),
                                             ts_tree_root_node(tree.value().get()), kMarkdown, {});
    ASSERT_EQ(scan.regions.size(), 2U);
    EXPECT_EQ(scan.regions[0].language_name, "python");
    ASSERT_EQ(scan.regions[0].ranges.size(), 1U);
    EXPECT_EQ(kMarkdown.substr(scan.regions[0].ranges[0].start_byte, 3), "def");
    EXPECT_EQ(scan.regions[1].language_name, "nosuchlang");
}

// Most Elixir files hold no template, and pay for no search.
TEST(Injections, AQueryThatSaysItsTextRunsOnlyWhereItIs) {
    const auto& elixir = test::language("elixir");
    const parse::CompiledQuery query(elixir.ts_language(),
                                     "((string (quoted_content) @injection.content)"
                                     " (#set! injection.text \"one|two\")"
                                     " (#set! injection.language \"heex\"))",
                                     "injections.scm");
    const auto regions = [&](std::string_view text) {
        const auto tree = parse::parse({.language = elixir.ts_language(),
                                        .bytes = text,
                                        .old_tree = nullptr,
                                        .included_ranges = {}},
                                       {});
        return parse::find_injections(query, ts_tree_root_node(tree.value().get()), text, {})
            .regions.size();
    };
    EXPECT_EQ(regions("x = \"a\"\n"), 0U);
    EXPECT_EQ(regions("one = \"a\"\n"), 1U);
    EXPECT_EQ(regions("x = \"two\"\n"), 1U);
}

TEST(Injections, ATemplateInASigilIsFound) {
    const auto facts = test::extract("elixir", "defmodule A do\n  def a(x), do: ~H\"<.b />\"\n"
                                               "  def c(x), do: ~s\"<.d />\"\nend\n");
    std::string called;
    for (std::size_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.refs.context[i] == extract::RefContext::call) {
            called += std::string(facts.str(facts.refs.name[i])) + "(" +
                      std::string(facts.str(facts.refs.receiver[i])) + ") ";
        }
    }
    EXPECT_EQ(called, "sigil_H() b() sigil_s() ") << "what is in a `~s` is a string";
}

TEST(Injections, GuestDefinitionsCarryHostOffsets) {
    const auto f = test::extract("markdown", kMarkdown);
    const auto hello = test::find_def(f, "hello");
    ASSERT_NE(hello, extract::kNone);
    EXPECT_EQ(f.defs.name_range[hello].start_line, 3U); // 0-based: the line after the fence
    EXPECT_EQ(kMarkdown.substr(f.defs.name_range[hello].bytes.begin, 5), "hello");
    EXPECT_NE(test::find_def(f, "Title"), extract::kNone); // the host's own sections survive
}

// fastapi@0.115.6 docs/de/docs/tutorial/query-params-str-validations.md,
// lines 151-171: an unterminated Python fence holding `= None`. The guest
// parse recovers with a zero-width MISSING identifier as the assignment's
// target, which used to become a definition with an empty name and abort the
// whole index at SymbolKey::make.
constexpr std::string_view kMissingName =
    "\n"
    "Und in Python 3.10 und dar\xc3\xbc"
    "ber macht:\n"
    "\n"
    "```Python\n"
    "q: str | None = Query(default=None)\n"
    "```\n"
    "\n"
    "... den Parameter optional, mit dem Defaultwert `None`, genauso wie:\n"
    "\n"
    "```Python\n"
    "q: str | None = None\n"
    "```\n"
    "\n"
    "Nur, dass die `Query`-Versionen den Parameter explizit als Query-Parameter deklarieren.\n"
    "\n"
    "/// info\n"
    "\n"
    "Bedenken Sie, dass:\n"
    "\n"
    "```Python\n"
    "= None\n";

TEST(Injections, ARecoveredZeroWidthNameIsNeverADefinition) {
    const auto f = test::extract("markdown", kMissingName);
    SCOPED_TRACE(extract::dump(f, kMissingName));
    for (std::size_t i = 0; i < f.defs.size(); ++i) {
        EXPECT_FALSE(f.str(f.defs.name[i]).empty()) << "def " << i;
    }
    for (std::size_t i = 0; i < f.refs.size(); ++i) {
        EXPECT_FALSE(f.str(f.refs.name[i]).empty()) << "ref " << i;
    }
    EXPECT_NE(test::find_def(f, "q"), extract::kNone);
    EXPECT_NO_THROW(static_cast<void>(extract::symbol_keys("docs/q.md", f)));
}

} // namespace
