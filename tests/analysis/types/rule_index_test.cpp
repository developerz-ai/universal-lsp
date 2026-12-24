// The rule index (analysis/types/rule_index.hpp) is built once per loaded
// plugin and shared: per file it was a fifth of a typed save's work. Counted,
// so a per-file build cannot come back unnoticed; read from several threads at
// once, so sharing it stays race-free (the tsan preset runs this suite).
#include "analysis/official_languages.hpp"
#include "analysis/types/rule_index.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/official.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace ulsp::analysis;

std::string python_file(int n) {
    const auto s = std::to_string(n);
    return "class Store" + s + ":\n    def get(self, key: str) -> str:\n        return key\n\n" +
           "def make" + s + "() -> Store" + s + ":\n    return Store" + s + "()\n\n" +
           "value = make" + s + "().get('k')\n";
}

std::string typescript_file(int n) {
    const auto s = std::to_string(n);
    return "class Repo" + s + " { find(id: string): number { return " + s + "; } }\n" +
           "const repo = new Repo" + s + "();\nconst found = repo.find('a');\n";
}

// In a process of its own: whatever ran before in this one may have loaded a
// plugin, and the count is the process's.
TEST(RuleIndexDeathTest, OneIndexPerLoadedPluginWhateverTheFileCount) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            const bool none = types::RuleIndex::built() == 0;
            const auto* python = types::builtin_rule_index("python");
            const bool one = python != nullptr && types::RuleIndex::built() == 1 &&
                             types::builtin_rule_index("python") == python;
            bool shared = true;
            for (int n = 0; n < 40; ++n) {
                // The save path (file_facts.cpp) and the hover path alike.
                const auto facts = test::extract("python", python_file(n));
                const auto in = test::infer_text("python", python_file(n));
                shared = shared && !facts.unparsed && &in.types->rules() == &python->rules();
            }
            const bool still_one = types::RuleIndex::built() == 1;
            const bool two = types::builtin_rule_index("typescript") != nullptr &&
                             types::RuleIndex::built() == 2;
            const bool none_untyped =
                types::builtin_rule_index("json") == nullptr && types::RuleIndex::built() == 2;
            std::exit(none && one && shared && still_one && two && none_untyped ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");
}

TEST(RuleIndex, EveryTier3LanguageIndexesItsOwnRulesAgainstItsGrammar) {
    for (const auto& row : official_rows()) {
        const auto* index = types::builtin_rule_index(row.id);
        ASSERT_EQ(index != nullptr, row.types) << row.id;
        if (index == nullptr) {
            continue;
        }
        EXPECT_EQ(&index->rules(), types::builtin_type_rules(row.id)) << row.id;
        EXPECT_EQ(index->language(), test::language(row.id).ts_language()) << row.id;
    }
}

TEST(RuleIndex, AnswersRowsAndFieldsFromTheGrammar) {
    const auto* index = types::builtin_rule_index("python");
    ASSERT_NE(index, nullptr);
    const auto built = types::RuleIndex::built();
    const types::RuleIndex copy(index->rules(), index->language());
    EXPECT_EQ(types::RuleIndex::built(), built + 1) << "each construction is counted";
    EXPECT_NE(copy.field_id("name"), 0U);
    EXPECT_EQ(copy.field_id("name"), index->field_id("name"));
    EXPECT_EQ(copy.field_id("no_such_field"), 0U);
    EXPECT_FALSE(copy.all_rows("identifier").empty());
    EXPECT_TRUE(copy.all_rows("no_such_node").empty());
    EXPECT_EQ(copy.instance_parameters(), index->instance_parameters());
    const std::string text = "x = 1\n";
    const auto in = test::infer_text("python", text);
    EXPECT_EQ(test::type_at(in, text, "x ="), "int");
}

// A field that a node leaves out is a null node, which the walk asks about too.
TEST(RuleIndex, ANullNodeHasNoRowAndBindsNothing) {
    for (const std::string language : {"python", "java"}) {
        const auto* index = types::builtin_rule_index(language);
        ASSERT_NE(index, nullptr);
        EXPECT_EQ(index->rows(TSNode{}).outside, nullptr) << language;
        EXPECT_EQ(index->binds(TSNode{}), types::RuleIndex::Binds::none) << language;
    }
}

TEST(RuleIndex, ATreeOfAnotherGrammarIsRefused) {
    const auto* python = types::builtin_rule_index("python");
    ASSERT_NE(python, nullptr);
    const std::string text = "const a = 1;\n";
    auto tree = parse::parse({.language = test::language("typescript").ts_language(),
                              .bytes = text,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {})
                    .value();
    EXPECT_THROW(types::infer(*python, ts_tree_root_node(tree.get()), text),
                 ulsp::core::InvariantError);
    EXPECT_THROW(const types::RuleIndex refused(python->rules(), nullptr),
                 ulsp::core::InvariantError);
}

// A null node has no tree to name a grammar: refused, not read through.
TEST(RuleIndex, ANullRootIsRefused) {
    const auto* python = types::builtin_rule_index("python");
    ASSERT_NE(python, nullptr);
    EXPECT_THROW(types::infer(*python, TSNode{}, "x = 1\n"), ulsp::core::InvariantError);
}

// Many workers infer through one index at once: the answers are the serial
// ones, and the tsan build sees no race.
TEST(RuleIndex, WorkersShareOneIndexAndAgreeWithASerialRun) {
    constexpr int kFiles = 12;
    std::vector<std::string> serial;
    for (int n = 0; n < kFiles; ++n) {
        const auto py = python_file(n);
        const auto ts = typescript_file(n);
        serial.push_back(test::infer_text("python", py).types->dump(py) +
                         test::infer_text("typescript", ts).types->dump(ts));
    }
    std::vector<std::string> parallel(kFiles);
    {
        std::vector<std::jthread> workers;
        workers.reserve(4);
        for (int w = 0; w < 4; ++w) {
            workers.emplace_back([&parallel, w] {
                for (int n = w; n < kFiles; n += 4) {
                    const auto py = python_file(n);
                    const auto ts = typescript_file(n);
                    parallel[static_cast<std::size_t>(n)] =
                        test::infer_text("python", py).types->dump(py) +
                        test::infer_text("typescript", ts).types->dump(ts);
                }
            });
        }
    }
    EXPECT_EQ(parallel, serial);
    EXPECT_NE(serial.front().find("Store0"), std::string::npos) << serial.front();
}

} // namespace
