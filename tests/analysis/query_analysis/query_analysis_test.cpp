// The product's query.c (cmake/patches/tree-sitter-query.cmake) against the pinned
// release's: the same analysis of every step, the same errors, the same matches, made by the
// query itself or given to it. A wrong analysis raises no error anywhere else: a pattern
// silently matches less, or twice.
#include "../support.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_analysis.h"
#include "query_build.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis {
namespace {

namespace fs = std::filesystem;
using test::language;

std::string examine(decltype(&upstream_examine) build, const TSLanguage* language,
                    const std::string& source, const std::vector<TSNode>& roots) {
    const std::unique_ptr<char, decltype(&std::free)> text(
        build(language, source.data(), static_cast<std::uint32_t>(source.size()), roots.data(),
              roots.size()),
        &std::free);
    return text.get();
}

/// What both builds say about `source`, and the patched one of a query that is given its
/// analysis. Fails the test when they differ.
std::string same(const TSLanguage* language, const std::string& source,
                 const std::vector<TSNode>& roots) {
    const auto expected = examine(&upstream_examine, language, source, roots);
    for (const auto& [build, name] : {std::pair{&patched_examine, "patched"},
                                      std::pair{&patched_examine_recalled, "recalled"}}) {
        const auto actual = examine(build, language, source, roots);
        if (actual != expected) {
            const auto at = static_cast<std::size_t>(std::ranges::mismatch(actual, expected).in1 -
                                                     actual.begin());
            const auto from = at < 200 ? 0 : at - 200;
            ADD_FAILURE() << "query:\n"
                          << source << "\nupstream: …" << expected.substr(from, 400) << "\n"
                          << name << ": …" << actual.substr(from, 400);
        }
    }
    return expected;
}

parse::TreeHandle parsed(std::string_view id, std::string_view text) {
    return parse::parse({.language = language(id).ts_language(),
                         .bytes = text,
                         .old_tree = nullptr,
                         .included_ranges = {}},
                        {})
        .value();
}

/// The sample sources of a language's plugin goldens.
std::vector<std::string> samples(std::string_view id) {
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(fs::path(ULSP_PLUGIN_SAMPLES) / id)) {
        if (entry.path().extension() != ".golden") {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    std::vector<std::string> out;
    out.reserve(files.size());
    for (const auto& file : files) {
        out.push_back(test::read_file(file.string()));
    }
    return out;
}

/// Writes patterns shaped like the nodes of a real tree, then bends them: other node
/// types, wildcards, quantifiers, anchors, alternatives, negated fields, groups with no
/// root. Some can match, some cannot, which the analysis has to tell apart.
class PatternWriter {
public:
    PatternWriter(const TSLanguage* language, TSNode root) : language_(language) {
        collect(root);
        for (std::uint32_t s = 0; s < ts_language_symbol_count(language); ++s) {
            if (ts_language_symbol_type(language, static_cast<TSSymbol>(s)) ==
                TSSymbolTypeRegular) {
                types_.emplace_back(ts_language_symbol_name(language, static_cast<TSSymbol>(s)));
            }
        }
    }

    std::string query() {
        std::string out;
        for (auto patterns = 1 + below(3); patterns > 0; --patterns) {
            out += below(4) == 0 ? "(" + node(some_node(), 2) + " " + node(some_node(), 1) + ")"
                                 : node(some_node(), 3);
            out += below(8) == 0 ? quantifier() + "\n" : "\n";
        }
        return out;
    }

private:
    void collect(TSNode node) {
        if (ts_node_is_named(node) && !ts_node_is_error(node)) {
            nodes_.push_back(node);
        }
        for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
            collect(ts_node_child(node, i));
        }
    }

    /// The same numbers every run: a failing query has to come back.
    std::size_t below(std::size_t n) {
        random_ = random_ * 6364136223846793005U + 1442695040888963407U;
        return static_cast<std::size_t>(random_ >> 33U) % n;
    }

    TSNode some_node() { return nodes_[below(nodes_.size())]; }

    std::string quantifier() { return std::string(1, "?*+"[below(3)]); }

    std::string capture() { return below(2) == 0 ? " @c" + std::to_string(below(4)) : ""; }

    std::string type(TSNode node) {
        switch (below(14)) {
        case 0:
            return types_[below(types_.size())];
        case 1:
            return "_";
        case 2:
            return "ERROR";
        default:
            return ts_node_type(node);
        }
    }

    std::string node(TSNode node, int depth) {
        if (!ts_node_is_named(node)) {
            std::string text;
            for (const char c : std::string_view(ts_node_type(node))) {
                text += c == '"' || c == '\\' ? std::string{'\\', c} : std::string(1, c);
            }
            return "\"" + text + "\"" + capture();
        }
        if (below(12) == 0 && depth > 0) {
            return "[" + this->node(node, depth - 1) + " " + this->node(some_node(), depth - 1) +
                   "]" + capture();
        }
        std::string out = "(" + type(node);
        if (below(10) == 0 && ts_language_field_count(language_) > 0) {
            out += std::string(" !") +
                   ts_language_field_name_for_id(
                       language_,
                       static_cast<TSFieldId>(1 + below(ts_language_field_count(language_))));
        }
        for (std::uint32_t i = 0; depth > 0 && i < ts_node_child_count(node); ++i) {
            if (below(2) == 0) {
                continue;
            }
            out += below(8) == 0 ? " . " : " ";
            if (const char* field = ts_node_field_name_for_child(node, i);
                field != nullptr && below(3) != 0) {
                out += std::string(field) + ": ";
            }
            out += this->node(ts_node_child(node, i), depth - 1);
            out += below(6) == 0 ? quantifier() : "";
        }
        return out + (below(16) == 0 ? " .)" : ")") + capture();
    }

    const TSLanguage* language_;
    std::vector<TSNode> nodes_;
    std::vector<std::string> types_;
    std::uint64_t random_ = 20261213;
};

class QueryAnalysis : public testing::TestWithParam<std::string> {};

TEST_P(QueryAnalysis, ShippedQueriesAreDecidedAsUpstreamDecides) {
    const auto& spec = language(GetParam()).spec();
    const auto* ts = language(GetParam()).ts_language();
    const auto& rules = spec.rules;
    const auto tags = rules.tags_query.empty() ? spec.grammar->tags_query : rules.tags_query.view();
    const auto texts = samples(GetParam());
    std::vector<parse::TreeHandle> trees;
    std::vector<TSNode> roots;
    for (const auto& text : texts) {
        trees.push_back(parsed(GetParam(), text));
        roots.push_back(ts_tree_root_node(trees.back().get()));
    }
    const std::string extraction = std::string(tags) + "\n" + std::string(rules.facts_query.view());
    for (const std::string_view query : {std::string_view(extraction), rules.locals_query.view(),
                                         rules.injections_query.view(), spec.highlights.view()}) {
        EXPECT_FALSE(same(ts, std::string(query), roots).starts_with("error"));
    }
}

TEST_P(QueryAnalysis, GeneratedQueriesAreDecidedAsUpstreamDecides) {
    const auto text = samples(GetParam()).front();
    const auto tree = parsed(GetParam(), text);
    const auto root = ts_tree_root_node(tree.get());
    PatternWriter writer(language(GetParam()).ts_language(), root);
    int accepted = 0;
    int impossible = 0;
    // On until both kinds came up: most patterns of a small grammar can match.
    for (int i = 0; i < 25 || ((accepted == 0 || impossible == 0) && i < 500); ++i) {
        const auto said = same(language(GetParam()).ts_language(), writer.query(), {root});
        accepted += said.starts_with("error") ? 0 : 1;
        impossible += said.starts_with("error 5 ") ? 1 : 0; // TSQueryErrorStructure
    }
    EXPECT_GT(accepted, 0);
    EXPECT_GT(impossible, 0);
}

/// `of(i)` around the text so far, `levels` times.
template <typename Wrap>
std::string nested(std::string inner, int levels, const Wrap& of) {
    for (int i = 0; i < levels; ++i) {
        inner = of(i, inner);
    }
    return inner;
}

// Many matches wait at once where nodes stand in one another, each for a node at its own depth, and
// a run looks only at those that a node concerns.
TEST(QueryWalk, InADeepTreeFindsWhatUpstreamFinds) {
    const auto text = "const x = " +
                      nested("a", 24,
                             [](int i, const std::string& inner) {
                                 const auto n = std::to_string(i);
                                 return i % 3 == 0   ? inner + ".m" + n + "(1, b)"
                                        : i % 3 == 1 ? "f" + n + "(c, " + inner + ")"
                                                     : "[" + inner + ", d + " + n + "]";
                             }) +
                      ";\n" + nested("g();", 12, [](int i, const std::string& inner) {
                          return i % 2 == 0 ? "if (a) { h(); " + inner + " } else { k(1); }"
                                            : "function f() { // one\n// two\n" + inner + " }";
                      });
    const auto tree = parsed("typescript", text);
    const auto root = ts_tree_root_node(tree.get());
    ASSERT_FALSE(ts_node_has_error(root));
    const auto* ts = language("typescript").ts_language();
    for (const char* const query :
         {"(call_expression function: (member_expression property: (_) @m)) @c",
          "(call_expression arguments: (arguments (_)* @a (identifier) @last)) @c",
          "(call_expression function: (_) @f arguments: (arguments . (_)? @first))",
          "((comment)+ @doc . (_) @said)", "(if_statement (_)* @any alternative: (_) @else)",
          "(call_expression (member_expression (call_expression (identifier) @f)))",
          "(array [(call_expression) @c (binary_expression) @b]* @all)"}) {
        EXPECT_FALSE(same(ts, query, {root}).starts_with("error")) << query;
    }
    PatternWriter writer(ts, root);
    int accepted = 0;
    for (int i = 0; i < 100; ++i) {
        accepted += same(ts, writer.query(), {root}).starts_with("error") ? 0 : 1;
    }
    EXPECT_GT(accepted, 30);
}

// `(a)?` matches nothing at every node too: such a match begins at the pattern's end, whose depth
// is no depth, and what upstream reckons with it fits in 16 bits.
TEST(QueryWalk, APatternWhoseRootIsOptionalMatchesAsUpstreams) {
    const std::string text = "f(g(1), [a, h(2)]);\nif (a) { b(); }\n";
    const auto tree = parsed("typescript", text);
    const auto root = ts_tree_root_node(tree.get());
    ASSERT_FALSE(ts_node_has_error(root));
    for (const char* const query :
         {"(call_expression (arguments))? @c", "(identifier)* @all", "(call_expression)?\n(_) @any",
          "(_) @any\n(call_expression (arguments (_)* @a))?",
          "[(identifier) (number)]? @one\n(array (_)? @first)", "((identifier) (arguments))?"}) {
        const auto said = same(language("typescript").ts_language(), query, {root});
        EXPECT_FALSE(said.starts_with("error")) << query;
        EXPECT_NE(said.find("pattern 0:"), std::string::npos) << query;
    }
}

// 16 bits of a depth begin again at 65,536 levels: a match that begins there stands behind one
// from further up, with a smaller number. The one from further up still has to be found.
TEST(QueryWalk, AMatchAroundATreeOf65000LevelsIsFound) {
    const std::string text =
        std::string(96, '!') + "[a, " + std::string(65447, '!') + "[b, 2], 1];\n";
    const auto tree = parsed("typescript", text);
    const auto root = ts_tree_root_node(tree.get());
    ASSERT_FALSE(ts_node_has_error(root));
    const auto said =
        same(language("typescript").ts_language(), "(array (identifier) @i (number) @n)", {root});
    EXPECT_NE(said.find("pattern 0: 0=identifier[97,98)"), std::string::npos);
}

std::vector<std::string> builtin_ids() {
    std::vector<std::string> out;
    for (const auto& grammar : grammars()) {
        out.emplace_back(grammar.id);
    }
    return out;
}

INSTANTIATE_TEST_SUITE_P(Languages, QueryAnalysis, testing::ValuesIn(builtin_ids()),
                         [](const auto& one) { return one.param; });

TEST(QueryAnalysisErrors, AreUpstreamsInKindAndPlace) {
    const std::string text = "class A { f(): number { return 1; } }\n";
    const auto tree = parsed("typescript", text);
    const auto* ts = language("typescript").ts_language();
    const auto said = [&](const std::string& query) {
        return same(ts, query, {ts_tree_root_node(tree.get())});
    };
    EXPECT_EQ(said("(program (program) @p)"), "error 5 at 9");
    EXPECT_EQ(said("(identifier)\n(class_declaration (return_statement))"), "error 5 at 32");
    EXPECT_EQ(said("(class_declaration body: (identifier))"), "error 5 at 19");
    EXPECT_EQ(said("(identifier (identifier))"), "error 5 at 12");
    EXPECT_EQ(said("(no_such_node)"), "error 2 at 1");
    EXPECT_EQ(said("(program no_field: (_))"), "error 3 at 9");
    EXPECT_EQ(said("(program"), "error 1 at 8");
    EXPECT_FALSE(said("").starts_with("error"));
}

/// The error of compiling `(program)` with `analysis` in place of its own; None: it compiled.
TSQueryError recalled(const std::string& analysis) {
    const std::string_view source = "(program) @p";
    std::uint32_t offset = 0;
    TSQueryError error = TSQueryErrorNone;
    const parse::QueryHandle query(
        ts_query_new_analyzed(language("typescript").ts_language(), source.data(),
                              static_cast<std::uint32_t>(source.size()), analysis.data(),
                              static_cast<std::uint32_t>(analysis.size()), &offset, &error));
    return error;
}

TEST(RecalledAnalysis, OfAnotherQueryIsRefused) {
    // Counts of steps (one, and the pattern's end), patterns and symbols; then a byte each.
    const std::string own{'\2', '\0', '\1', '\0', '\0', '\0', '\1', '\6', '\0'};
    EXPECT_EQ(recalled(own), TSQueryErrorNone);
    EXPECT_EQ(recalled(own.substr(0, own.size() - 1)), TSQueryErrorLanguage);
    EXPECT_EQ(recalled(own + '\0'), TSQueryErrorLanguage);
    EXPECT_EQ(recalled(std::string(3, '\0')), TSQueryErrorLanguage);
    for (const std::size_t count : {0U, 1U, 2U, 3U, 4U, 5U}) {
        auto other = own;
        ++other[count];
        EXPECT_EQ(recalled(other), TSQueryErrorLanguage) << "count byte " << count;
    }
}

} // namespace
} // namespace ulsp::analysis
