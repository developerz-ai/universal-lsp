// Semantic tokens: the paint rule of lsp::highlight on queries written here
// (last pattern wins a node, an inner node its bytes), and what the wire says:
// sorted, never overlapping, one line each, lengths in the session's units.
#include "analysis/parse/parser_pool.hpp"
#include "engine/lsp/highlight.hpp"
#include "lsp_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

namespace ulsp::test {
namespace {

using analysis::parse::Language;
using analysis::parse::LanguageRegistry;

constexpr std::uint32_t to_the_end = std::numeric_limits<std::uint32_t>::max();

analysis::parse::TreeHandle parsed(const Language& language, const std::string& source) {
    return analysis::parse::parse({.language = language.ts_language(),
                                   .bytes = source,
                                   .old_tree = nullptr,
                                   .included_ranges = {}},
                                  {})
        .value();
}

/// The highlights of `source` that touch [from, to).
std::vector<lsp::Highlight> highlights(const Language& language, const std::string& source,
                                       std::uint32_t from = 0, std::uint32_t to = to_the_end,
                                       const lsp::HighlightScan* scan = nullptr) {
    const auto tree = parsed(language, source);
    return lsp::highlight({.language = &language,
                           .registry = &LanguageRegistry::builtin(),
                           .root = ts_tree_root_node(tree.get()),
                           .source = source,
                           .from = from,
                           .to = to,
                           .stop = {},
                           .scan = scan});
}

/// "style text".
std::string shown(const lsp::Highlight& h, const std::string& source) {
    return lsp::style_name(h.style) + " " + source.substr(h.begin, h.end - h.begin);
}

std::vector<std::string> painted(const Language& language, const std::string& source,
                                 std::uint32_t from = 0, std::uint32_t to = to_the_end) {
    std::vector<std::string> out;
    std::uint32_t covered = 0;
    for (const auto& h : highlights(language, source, from, to)) {
        EXPECT_LE(covered, h.begin) << "overlaps the one before";
        EXPECT_LT(h.begin, h.end);
        covered = h.end;
        out.push_back(shown(h, source));
    }
    return out;
}

std::vector<std::string> json(const std::string& query, const std::string& source) {
    const Language language(analysis::parse::LanguageSpec{.grammar = analysis::find_grammar("json"),
                                                          .rules = {},
                                                          .highlights = query,
                                                          .origin = "plugins/demo",
                                                          .extensions = {},
                                                          .file_names = {},
                                                          .interpreters = {},
                                                          .aliases = {},
                                                          .imports = {},
                                                          .entrypoints = {}});
    return painted(language, source);
}

std::vector<std::string> official(std::string_view id, const std::string& source) {
    return painted(*LanguageRegistry::builtin().find(id), source);
}

using Lines = std::vector<std::string>;

TEST(Highlight, TheLastPatternOnANodeWins) {
    const std::string source = R"({"a": "b"})";
    EXPECT_EQ(json("(string) @string (pair key: (string) @property)", source),
              (Lines{R"(property "a")", R"(string "b")"}));
    EXPECT_EQ(json("(pair key: (string) @property) (string) @string", source),
              (Lines{R"(string "a")", R"(string "b")"}));
}

TEST(Highlight, AnInnerNodePaintsOverTheOneAroundIt) {
    const std::string source = R"({"a": [1, 22]})";
    // Whichever pattern comes first.
    EXPECT_EQ(json("(number) @number (array) @comment", source),
              (Lines{"comment [", "number 1", "comment , ", "number 22", "comment ]"}));
    EXPECT_EQ(json("(array) @comment (number) @number", source),
              (Lines{"comment [", "number 1", "comment , ", "number 22", "comment ]"}));
}

TEST(Highlight, OfTwoNodesOnTheSameBytesTheInnerWins) {
    // `document` and its one value span the same text.
    EXPECT_EQ(json("(number) @number (document) @comment", "42"), (Lines{"number 42"}));
}

TEST(Highlight, TheBlanksBetweenInnerTokensAreNoToken) {
    EXPECT_EQ(
        json(R"((pair) @comment (string) @string ":" @operator (number) @number)", R"({"a" : 1})"),
        (Lines{R"(string "a")", "operator :", "number 1"}));
}

TEST(Highlight, EmbeddedCodeIsPlainUnlessCaptured) {
    EXPECT_EQ(json("(object) @string (array) @embedded (number) @number", R"({"a": [1, true]})"),
              (Lines{R"(string {"a": )", "number 1", "string }"}));
}

TEST(Highlight, ACaptureTheLegendDoesNotKnowPaintsNothing) {
    EXPECT_EQ(json("(number) @number (number) @spell", "42"), (Lines{"number 42"}));
}

TEST(Highlight, AQueryThatDoesNotCompileNamesItsPluginAndFile) {
    try {
        (void)json("(no_such_node) @keyword", "1");
        FAIL() << "a broken query was accepted";
    } catch (const core::ConfigError& error) {
        EXPECT_NE(std::string(error.what()).find("plugins/demo highlights.scm"), std::string::npos)
            << error.what();
    }
}

TEST(Highlight, APluginWithoutHighlightsHasNoTokens) {
    EXPECT_TRUE(json("", R"({"a": 1})").empty());
}

TEST(Highlight, RubyLocalsAreVariablesAndOtherBareNamesAreCalls) {
    EXPECT_EQ(official("ruby", "def total(items)\n  sum = region\n  sum\nend\n"),
              (Lines{"keyword def", "method total", "parameter items", "variable sum",
                     "operator =", "method region", "variable sum", "keyword end"}));
}

TEST(Highlight, AnInjectedLanguagePaintsItsOwnRangesOnly) {
    // The <b> element of the one HTML document spans the Ruby between its tags.
    EXPECT_EQ(official("erb", "<b><%= count + 1 %></b>"),
              (Lines{"keyword <%=", "method count", "number 1", "keyword %>"}));
}

TEST(Highlight, InjectionsNest) {
    const auto lines = official("erb", "<script>let a = 1;</script><% b = 2 %>");
    EXPECT_NE(std::ranges::find(lines, "keyword let"), lines.end()) << "ERB -> HTML -> JavaScript";
    EXPECT_NE(std::ranges::find(lines, "variable b"), lines.end());
}

TEST(Highlight, ARangeCutsNoTokenOutOfShape) {
    const auto* python = LanguageRegistry::builtin().find("python");
    EXPECT_EQ(painted(*python, "f\"left{x}right\"", 2, 6), (Lines{"string f\"left"}));
    EXPECT_TRUE(painted(*python, "f\"left{x}right\"", 3, 3).empty()) << "nothing is in it";
}

// ERB -> HTML -> JavaScript: the script's text spans the Ruby, its parser must not.
TEST(Highlight, ANestedInjectionReadsOnlyItsHostsText) {
    EXPECT_EQ(official("erb", "<script>let a = \"<%= 'x\"y'.length %>\";</script>"),
              (Lines{"keyword let", "variable a", "operator =", "string \"",
                     "keyword <%=", "string 'x\"y'", "method length", "keyword %>", "string \""}));
}

/// Every range of `source` answers what the whole file does there.
void expect_ranges_agree(const Language& language, const std::string& source) {
    const auto size = static_cast<std::uint32_t>(source.size());
    const auto whole = highlights(language, source, 0, size);
    ASSERT_GT(whole.size(), 3U);
    for (std::uint32_t from = 0; from < size; ++from) {
        for (std::uint32_t to = from + 1; to <= size; ++to) {
            Lines expected;
            for (const auto& h : whole) {
                if (h.end > from && h.begin < to) {
                    expected.push_back(shown(h, source));
                }
            }
            ASSERT_EQ(painted(language, source, from, to), expected)
                << language.id() << " [" << from << ", " << to << ")";
        }
    }
}

// Injections (nested ones too) and captures past its ends still split the tokens that
// reach out of a range.
TEST(Highlight, ARangeAnswersWhatTheWholeFileDoes) {
    for (const auto& [id, source] :
         {std::pair<std::string_view, std::string>{"python", "s = f\"a{x}b{1}c\"  # d\n"},
          {"ruby", "def total(items)\n  sum = region\n  \"a#{sum}b\"\nend\n"},
          {"php", "<p><?php use A\\ORM\\B; f(\"a{$b}c\"); ?></p>"},
          {"erb", "<b id=\"c\"><%= count + 1 %></b><script>let a = `b${c}d`;</script>"},
          {"erb", "<script>f(\"<%= 'x\"y' %>\", 1);</script>"},
          {"markdown", "# A `b` c\n\n```python\nx = f\"l{y}r\"\n```\n\n*d `e` f*\n"}}) {
        expect_ranges_agree(*LanguageRegistry::builtin().find(id), source);
    }
}

// What a request reads of the whole file is kept with the document's version: the
// next one, of any range, reads none of it again and answers the same.
TEST(Highlight, RangesOfOneTextShareWhatIsReadOfAllOfIt) {
    for (const auto& [id, source] :
         {std::pair<std::string_view, std::string>{
              "ruby", "def total(items)\n  sum = region\n  \"a#{sum}b\"\nend\n"},
          {"erb", "<b id=\"c\"><%= count + 1 %></b><script>let a = `b${c}d`;</script>"}}) {
        const auto& language = *LanguageRegistry::builtin().find(id);
        const auto tree = parsed(language, source);
        const TSNode root = ts_tree_root_node(tree.get());
        const lsp::HighlightScan scan;
        const auto* locals = scan.locals(language, root, source, {});
        const auto injections = scan.injections(language, root, source, {});
        for (std::uint32_t at = 0; at < source.size(); at += 5) {
            const auto alone = highlights(language, source, at, at + 12);
            const auto shared = highlights(language, source, at, at + 12, &scan);
            ASSERT_EQ(shared.size(), alone.size()) << id << " at " << at;
            for (std::size_t i = 0; i < shared.size(); ++i) {
                EXPECT_EQ(shown(shared[i], source), shown(alone[i], source));
            }
        }
        EXPECT_EQ(scan.locals(language, root, source, {}), locals);
        EXPECT_EQ(scan.injections(language, root, source, {}).data(), injections.data());
    }
}

TEST(Highlight, OfTwoInjectionsOnTheSameTextTheFirstKeepsIt) {
    auto spec = LanguageRegistry::builtin().find("json")->spec();
    spec.highlights = "(null) @keyword";
    spec.rules.injections_query =
        R"(((array) @injection.content (#set! injection.language "python"))
                                     ((string) @injection.content (#set! injection.language "ruby")))";
    const Language language(spec);
    const std::string source = R"({"a#b": ["c#d", 1], "e": null})";
    // The array is Python's, the string in it too; the strings outside it are Ruby's.
    EXPECT_EQ(painted(language, source), (Lines{R"(string "a#b")", R"(string "c#d")", "number 1",
                                                R"(string "e")", "keyword null"}));
    expect_ranges_agree(language, source);
}

// ---- the wire

struct Units {
    const char* encoding;
    std::uint32_t emoji; // the width of U+1F600
};

using Token = std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::string>;

class SemanticTokens : public LspFixture, public testing::WithParamInterface<Units> {
protected:
    void SetUp() override {
        const auto result = start(std::string(R"([")") + GetParam().encoding + R"("])");
        const auto legend =
            result.require("capabilities").require("semanticTokensProvider").require("legend");
        for (const auto& t : legend.require("tokenTypes").elements()) {
            types_.emplace_back(t.as_string());
        }
    }

    /// Absolute (line, column, length, type), as the client sees them.
    std::vector<Token> tokens(const std::string& name, const std::string& text,
                              const std::string& language) {
        const auto u = uri(name);
        open(u, text, language);
        const auto data = request("textDocument/semanticTokens/full",
                                  R"({"textDocument":{"uri":")" + u + R"("}})")
                              .result()
                              .require("data")
                              .elements();
        std::vector<Token> out;
        std::uint32_t line = 0;
        std::uint32_t column = 0;
        for (std::size_t i = 0; i + 4 < data.size(); i += 5) {
            const auto down = data[i].as_uint32();
            line += down;
            column = (down == 0 ? column : 0) + data[i + 1].as_uint32();
            out.emplace_back(line, column, data[i + 2].as_uint32(),
                             types_.at(data[i + 3].as_uint32()));
        }
        return out;
    }

    std::vector<std::string> types_;
};

TEST_P(SemanticTokens, ASplitMultiLineStringKeepsItsUnits) {
    const std::uint32_t e = GetParam().emoji;
    // f"""<emoji>{x}<emoji>
    // <emoji>{y}"""
    const auto got = tokens("s.py",
                            "s = f\"\"\"\xF0\x9F\x98\x80{x}\xF0\x9F\x98\x80\n"
                            "\xF0\x9F\x98\x80{y}\"\"\"\n",
                            "python");
    EXPECT_EQ(got, (std::vector<Token>{
                       {0, 0, 1, "variable"},
                       {0, 2, 1, "operator"},
                       {0, 4, 4 + e, "string"}, // f""" and the emoji
                       {0, 9 + e, 1, "variable"},
                       {0, 11 + e, e, "string"}, // up to the line's end
                       {1, 0, e, "string"},
                       {1, 1 + e, 1, "variable"},
                       {1, 3 + e, 3, "string"},
                   }));
}

TEST_P(SemanticTokens, AFencedBlockIsItsOwnLanguage) {
    const std::uint32_t e = GetParam().emoji;
    const auto got = tokens(
        "n.md", "# \xF0\x9F\x98\x80 T\n\n```python\nx = \"\xF0\x9F\x98\x80\"\n```\n", "markdown");
    const auto has = [&](const Token& t) { return std::ranges::find(got, t) != got.end(); };
    EXPECT_TRUE(has({3, 0, 1, "variable"}));
    EXPECT_TRUE(has({3, 4, 2 + e, "string"}));
    for (std::size_t i = 1; i < got.size(); ++i) {
        const auto& [line, column, length, type] = got[i - 1];
        EXPECT_TRUE(line < std::get<0>(got[i]) || column + length <= std::get<1>(got[i]))
            << "token " << i << " overlaps the one before";
    }
}

INSTANTIATE_TEST_SUITE_P(Encodings, SemanticTokens,
                         testing::Values(Units{"utf-8", 4}, Units{"utf-16", 2}, Units{"utf-32", 1}),
                         [](const auto& param_info) {
                             return "utf" + std::string(param_info.param.encoding).substr(4);
                         });

class SemanticTokensLegend : public LspFixture {};

// A client stores indexes into the legend: an entry never moves.
TEST_F(SemanticTokensLegend, IsPinned) {
    const auto legend = start(R"(["utf-16"])")
                            .require("capabilities")
                            .require("semanticTokensProvider")
                            .require("legend");
    const auto joined = [](const rpc::JsonValue& list) {
        std::string out;
        for (const auto& v : list.elements()) {
            out += std::string(v.as_string()) + " ";
        }
        return out;
    };
    EXPECT_EQ(
        joined(legend.require("tokenTypes")),
        "namespace type class enum interface struct typeParameter parameter variable property "
        "enumMember event function method macro keyword modifier comment string number regexp "
        "operator decorator label ");
    EXPECT_EQ(joined(legend.require("tokenModifiers")),
              "declaration definition readonly static deprecated abstract async modification "
              "documentation defaultLibrary ");
}

TEST_F(SemanticTokensLegend, AModuleIsANamespace) {
    start();
    const auto u = uri("shop.ex");
    open(u, "alias Shop.Repo\n", "elixir");
    const auto data =
        request("textDocument/semanticTokens/full", R"({"textDocument":{"uri":")" + u + R"("}})")
            .result()
            .require("data")
            .elements();
    ASSERT_EQ(data.size(), 10U) << "`alias` and `Shop.Repo`";
    EXPECT_EQ(data[6].as_int(), 6); // column: `Shop.Repo`
    EXPECT_EQ(data[7].as_int(), 9); // its length
    EXPECT_EQ(data[8].as_int(), 0); // "namespace"
}

} // namespace
} // namespace ulsp::test
