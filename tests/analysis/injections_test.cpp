// Embedded languages: regions are found by the host's injections query and
// extracted with the guest language, at host-file offsets.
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
    const auto scan = parse::find_injections(*md.injections(),
                                             ts_tree_root_node(tree.value().get()), kMarkdown, {});
    ASSERT_EQ(scan.regions.size(), 2U);
    EXPECT_EQ(scan.regions[0].language_name, "python");
    ASSERT_EQ(scan.regions[0].ranges.size(), 1U);
    EXPECT_EQ(kMarkdown.substr(scan.regions[0].ranges[0].start_byte, 3), "def");
    EXPECT_EQ(scan.regions[1].language_name, "nosuchlang");
}

TEST(Injections, GuestDefinitionsCarryHostOffsets) {
    const auto f = test::extract("markdown", kMarkdown);
    const auto hello = test::find_def(f, "hello");
    ASSERT_NE(hello, extract::kNone);
    EXPECT_EQ(f.defs.name_range[hello].start_line, 3U); // 0-based: the line after the fence
    EXPECT_EQ(kMarkdown.substr(f.defs.name_range[hello].bytes.begin, 5), "hello");
    EXPECT_NE(test::find_def(f, "Title"), extract::kNone); // the host's own sections survive
}

} // namespace
