// FileFacts::code_spans: the inline code of a Markdown file's prose, with its
// line and section, by CommonMark's rules.
#include "../../analysis/src/extract/code_spans.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <memory_resource>
#include <random>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;

using Spans = std::vector<std::string>;

/// `<1-based line>:<text>@<section>`, in file order.
Spans spans(std::string_view markdown) {
    const auto f = test::extract("markdown", markdown);
    const auto& s = *f.code_spans;
    Spans out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        out.push_back(std::to_string(s.line[i] + 1) + ":" + std::string(f.str(s.text[i])) + "@" +
                      std::string(f.str(s.section[i])));
    }
    return out;
}

TEST(CodeSpans, CarryTheirLineAndTheNearestHeading) {
    EXPECT_EQ(
        spans("`a` then `b`\n\n# One `c`\n\n- item\n  `d`\n\nTwo\n---\n\n> quote\n> `e`\n\n"
              "### Three ###\n\n`f`"),
        (Spans{"1:a@", "1:b@", "3:c@# One `c`", "6:d@# One `c`", "12:e@## Two", "16:f@### Three"}));
}

TEST(CodeSpans, CodeBlocksAndHtmlHoldNone) {
    EXPECT_EQ(spans("```\n`a`\n```\n\n    `b`\n\n<div>\n`c`\n</div>\n\n- ~~~\n  `d`\n  ~~~\n\n"
                    "x <!-- `e` --> `f`\n"),
              (Spans{"15:f@"}));
    EXPECT_EQ(spans(""), Spans{});
    EXPECT_EQ(spans("no code\n"), Spans{});
}

TEST(CodeSpans, InlineSpansOutsideCodeBlocks) {
    EXPECT_EQ(spans("# Title\r\nUse `a` and ``b`c`` and `` `d` ``.\r\n"),
              (Spans{"2:a@# Title", "2:b`c@# Title", "2:`d`@# Title"}));
    EXPECT_EQ(spans("```ts\n`no`\n```\n~~~~\n`no`\n```\n`still no`\n~~~~\n`yes`"), Spans{"9:yes@"})
        << "a fence closes only on its own marker, at least as long; no final newline";
    EXPECT_EQ(spans("para\n\n    `code`\n    `code`\n\n## Two ##\n`x`\n"), Spans{"7:x@## Two"});
    // CommonMark: the first backtick pairs with the next one; a lone `` run is literal.
    EXPECT_EQ(spans("first ` tick and `then`\n``\n`🙂`"), (Spans{"1:tick and@", "3:🙂@"}));
    EXPECT_TRUE(spans("").empty());
    EXPECT_EQ(spans("> ```ts\n> `quoted code`\n> ```\n> `quoted prose`\n"),
              Spans{"4:quoted prose@"})
        << "a fence inside a blockquote is still a fence";
    EXPECT_EQ(spans("> ```\n> `in code`\n\n`after the quote`\n"), Spans{"4:after the quote@"})
        << "an unclosed quoted fence ends with its blockquote";
    EXPECT_EQ(spans("- item\n\n  ```ts\n  `listed code`\n  ```\n- `item prose`\n"),
              Spans{"6:item prose@"})
        << "a fence inside a list item is code";
    EXPECT_EQ(spans("<!--\n`hidden`\n-->\n\nShown `x` <!-- `also hidden` -->\n"), Spans{"5:x@"})
        << "HTML comments are not rendered";
    EXPECT_EQ(spans("The marker `<!--` precedes `Store.gone`. <!-- `hidden`\n"
                    "still hidden `x` --> then `Store.kept`.\n"),
              (Spans{"1:<!--@", "1:Store.gone@", "2:Store.kept@"}));
    EXPECT_EQ(spans("See `\nStore.gone ` for details.\n"), Spans{"1:Store.gone@"});
    EXPECT_EQ(spans("<span title=\"`Store.gone`\">text</span> and `Store.kept`.\n"),
              Spans{"1:Store.kept@"});
    EXPECT_EQ(spans("> See `\n> Store.gone ` then `Store.kept`.\n"),
              (Spans{"1:Store.gone@", "2:Store.kept@"}));
    EXPECT_EQ(spans("Escaped \\`literal and `Store.kept`.\n"), Spans{"1:Store.kept@"});
    EXPECT_EQ(spans("Title `t`\n=====\n\n`y`\n"), (Spans{"1:t@# Title `t`", "4:y@# Title `t`"}));
    EXPECT_EQ(spans("```a``` then `b`\n`c`\n"), (Spans{"1:a@", "1:b@", "2:c@"}))
        << "a backtick run with a backtick after it is an inline span, not a fence";
}

TEST(CodeSpans, DelimitersAreWholeBacktickRuns) {
    EXPECT_EQ(spans("`` a`b `` `c` \\`d` e\n\n``f` `g`` h\n\n`` `i` ``\n\n` ` `\t`\n"),
              (Spans{"1:a`b@", "1:c@", "3:f` `g@", "5:`i`@"}));
}

TEST(CodeSpans, LineEndsInsideOneAreSpaces) {
    EXPECT_EQ(spans("x\n`a\nb` `c\r\nd`\n\n> `e\n> f`\n"), (Spans{"2:a b@", "3:c d@", "6:e f@"}));
}

TEST(CodeSpans, TableCellsAreProse) {
    EXPECT_EQ(
        spans("# T\n\n| `a` | b `c` `d` |\n|---|:-:|\n| `e\\|f` | |\n| `g` |\n\n"
              "> | `h` |\n> | - |\n> | i `j` |\n"),
        (Spans{"3:a@# T", "3:c@# T", "3:d@# T", "5:e|f@# T", "6:g@# T", "8:h@# T", "10:j@# T"}));
}

TEST(CodeSpans, EscapedPipesOfACell) {
    EXPECT_EQ(spans("| `\\|a\\b\\|\\|` | `\\` |\n|---|---|\n"), (Spans{"1:|a\\b||@", "1:\\@"}));
    std::string pipes;
    for (int i = 0; i < 100; ++i) {
        pipes += "\\|";
    }
    EXPECT_EQ(spans("| `" + pipes + "` |\n|---|\n"), (Spans{"1:" + std::string(100, '|') + "@"}));
}

/// Every block of prose that needs no parser, read both ways.
TEST(CodeSpans, PairingBackticksAnswersWhatTheGrammarAnswers) {
    const std::vector<std::string_view> tokens{
        "`",  "`",  "`", "``", "a",    "b c", " ",      "\n", "\r\n", "*", "_",
        "**", "~",  "[", "]",  "](u)", "](",  ")",      "(",  "!",    "|", "&amp;",
        "#",  "\"", "é", "\\", "<b>",  "$",   "://x.y", "> ", "- "};
    std::mt19937 random(20261212); // the same blocks every run
    std::size_t paired = 0;
    for (int i = 0; i < 60'000; ++i) {
        const bool title = i % 4 == 0; // one in four stands in a link's title
        std::string prose = title ? "[a](u \"" : "";
        for (auto n = 2 + random() % 24; n != 0; --n) {
            prose += tokens[random() % tokens.size()];
        }
        prose += title ? "\")" : "";
        std::vector<extract::detail::InlineCode> fast;
        if (!extract::detail::pair_code(prose, fast)) {
            EXPECT_TRUE(fast.empty());
            continue;
        }
        ++paired;
        std::vector<extract::detail::InlineCode> parsed;
        ASSERT_TRUE(extract::detail::parse_code(prose, {}, parsed));
        ASSERT_EQ(fast, parsed) << prose;
    }
    EXPECT_GT(paired, 4'000U);
}

/// A link target with parentheses of its own takes the backtick with it.
TEST(CodeSpans, ALinkTargetIsLeftToTheGrammar) {
    std::vector<extract::detail::InlineCode> fast;
    EXPECT_FALSE(extract::detail::pair_code("[](](u)://x.y`a://x.y#\n)`", fast));
    EXPECT_FALSE(extract::detail::pair_code("[a](`b`) `c`", fast));
    EXPECT_FALSE(extract::detail::pair_code("[label](url \"title ) `Store.gone`\")", fast));
    EXPECT_FALSE(extract::detail::pair_code("[label](url 'title ) `Store.gone`')", fast));
    EXPECT_EQ(spans("[label](url \"title ) `Store.gone`\") `Store.kept`\n"),
              Spans{"1:Store.kept@"});
    EXPECT_TRUE(extract::detail::pair_code("[`a`](b) `c`", fast));
    EXPECT_EQ(fast.size(), 2U);
}

/// Simple spans need no parser, whose stop check they would otherwise miss.
TEST(CodeSpans, AStoppedCallReportsIt) {
    const std::string_view source = "Use `foo`.\n\nAnd `bar`.\n";
    const auto* markdown = parse::LanguageRegistry::builtin().find("markdown");
    const auto tree = parse::parse({markdown->ts_language(), source, nullptr, {}}, {}).value();
    const auto root = ts_tree_root_node(tree.get());
    extract::FileFacts facts;
    EXPECT_TRUE(extract::detail::code_spans_into(facts, root, source, {},
                                                 std::pmr::get_default_resource()));
    EXPECT_EQ(facts.code_spans->size(), 2U);
    std::stop_source stop;
    stop.request_stop();
    extract::FileFacts stopped;
    EXPECT_FALSE(extract::detail::code_spans_into(stopped, root, source, stop.get_token(),
                                                  std::pmr::get_default_resource()));
    EXPECT_EQ(stopped.code_spans->size(), 0U);
}

TEST(CodeSpans, OtherLanguagesHaveNone) {
    EXPECT_FALSE(test::extract("python", "# `a`\nx = 1\n").code_spans.allocated());
}

} // namespace
