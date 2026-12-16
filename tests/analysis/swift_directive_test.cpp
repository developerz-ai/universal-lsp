// Ordinary Swift source at the compiler-directive boundary: the pinned scanner
// read past its short directive keywords on these inputs (ASan global-buffer-
// overflow in find_possible_compiler_directive). Extraction must return with
// well-formed facts; fuzz_extract's "y#if" seed is one of these cases.
#include "facts_invariants.hpp"
#include "support.hpp"

#include <gtest/gtest.h>
#include <tree_sitter/api.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;

TEST(SwiftDirective, BoundariesAndPartialFormsExtract) {
    constexpr std::array<std::string_view, 11> kSources{
        "#if",     // EOF straight after the keyword: the crash artifact's text.
        "#elseif", // EOF after a longer keyword.
        "#endif",
        "#i",                    // Prefix of a keyword, then EOF.
        "#if\n",                 // Keyword followed by a line ending.
        "#ifX",                  // Keyword followed immediately by an identifier.
        "#if ",                  // Keyword followed by a space, then EOF.
        "#if x",                 // Keyword followed by a space and an identifier.
        "#if flag\nlet y = 1\n", // A directive with its condition and a following line.
        "y#if",                  // The fuzz artifact's bytes after the language selector.
        "y#if\nlet x = 1\n",
    };
    for (const std::string_view text : kSources) {
        SCOPED_TRACE(text);
        const auto facts = test::extract("swift", text);
        test::expect_well_formed(facts, text);
    }
}

/// The directive tokens the scanner handed the parser, in order.
std::vector<std::string> directives(TSNode node) {
    std::vector<std::string> found;
    const std::string_view type = ts_node_type(node);
    if (ts_node_child_count(node) == 0 && type.starts_with('#') && type.size() > 1) {
        found.emplace_back(type);
    }
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        std::ranges::move(directives(ts_node_child(node, i)), std::back_inserter(found));
    }
    return found;
}

// Bounding the scan must not lose the directive whose keyword ends the file.
TEST(SwiftDirective, AKeywordEndingTheFileIsStillADirective) {
    const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser{ts_parser_new(),
                                                                        ts_parser_delete};
    ASSERT_TRUE(ts_parser_set_language(parser.get(), test::language("swift").ts_language()));
    const auto tokens = [&](std::string_view text) {
        const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree{
            ts_parser_parse_string(parser.get(), nullptr, text.data(),
                                   static_cast<std::uint32_t>(text.size())),
            ts_tree_delete};
        return directives(ts_tree_root_node(tree.get()));
    };
    using Tokens = std::vector<std::string>;
    EXPECT_EQ(tokens("#if"), Tokens{"#if"});
    EXPECT_EQ(tokens("#elseif"), Tokens{"#elseif"});
    EXPECT_EQ(tokens("#else"), Tokens{"#else"});
    EXPECT_EQ(tokens("#endif"), Tokens{"#endif"});
    EXPECT_EQ(tokens("#if flag\nlet y = 1\n#endif"), (Tokens{"#if", "#endif"}));
    EXPECT_EQ(tokens("#i"), Tokens{});
}

} // namespace
