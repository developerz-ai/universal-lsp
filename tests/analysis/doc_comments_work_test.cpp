// What finding the doc of a definition costs (extract/doc_comments.hpp), counted in what is
// asked of tree-sitter.
#include "project.hpp"
#include "tree_reads.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <tuple>

namespace {

using namespace ulsp::analysis;

struct DocFixture {
    const char* language;
    const char* head;
    const char* definition;
};

class DocCommentsByLanguage : public testing::TestWithParam<DocFixture> {};

// Each looks at what stands above it: its own comment, never its siblings.
TEST_P(DocCommentsByLanguage, OfTenThousandDefinitionsCostTheirNumber) {
    const auto& [language, head, definition] = GetParam();
    const auto steps = [&](int count) {
        SCOPED_TRACE(count);
        std::string text(head);
        for (int i = 0; i < count; ++i) {
            std::string one(definition);
            text += one.replace(one.find('#', one.find('_')), 1, std::to_string(i));
        }
        test::reset_tree_reads();
        const auto facts = test::extract(language, text);
        EXPECT_FALSE(facts.partial);
        EXPECT_GE(facts.defs.size(), static_cast<std::size_t>(count));
        EXPECT_FALSE(facts.defs.doc.empty() || facts.defs.doc.back().empty());
        return test::tree_reads().steps();
    };
    const auto few = steps(1'000);
    const auto many = steps(10'000);
    EXPECT_LE(many, 11 * few) << few << " steps for 1000";
}

INSTANTIATE_TEST_SUITE_P(
    Languages, DocCommentsByLanguage,
    testing::Values(DocFixture{"rust", "", "/// d\n#[inline]\npub fn f_#() {}\n"},
                    DocFixture{"java", "", "/** d */\n@A\nclass C_# {}\n"},
                    DocFixture{"cpp", "", "/// d\ntemplate <class T>\nclass C_# {};\n"},
                    DocFixture{"go", "package p\n", "// d\ntype T_# struct{}\n"},
                    DocFixture{"ruby", "", "# d\ndef f_#\nend\n"}),
    [](const auto& test_case) { return std::string(test_case.param.language); });

// `int v0, v1, ...;` is one node with one doc, which each of its names has. Against the same
// file with a blank line before the declaration, which has all of it but the doc.
TEST(DocComments, OfManyDefinitionsOnOneNodeAreReadOnce) {
    constexpr int kCount = 1000;
    for (const auto& [language, head, before, after] :
         {std::tuple{"c", "", "int ", ";\n"}, std::tuple{"go", "package p\n", "var ", " int\n"}}) {
        const auto reads = [&](std::string_view between, bool documented) {
            std::string text(head);
            for (int i = 0; i < kCount; ++i) {
                text += "// a line of words\n";
            }
            text.append(between).append(before);
            for (int i = 0; i < kCount; ++i) {
                text += (i == 0 ? "v" : ", v") + std::to_string(i);
            }
            text += after;
            test::reset_tree_reads();
            const auto facts = test::extract(language, text);
            EXPECT_EQ(facts.defs.size(), static_cast<std::size_t>(kCount)) << language;
            for (const auto doc : facts.defs.doc) {
                EXPECT_EQ(!doc.empty(), documented) << language;
                EXPECT_EQ(doc, facts.defs.doc[0]) << language;
            }
            return test::tree_reads().steps() + test::tree_reads().start_reads;
        };
        const auto apart = reads("\n", false);
        const auto documented = reads("", true);
        EXPECT_LE(documented, apart + 10 * kCount) << language;
    }
}

} // namespace
