// A seed of random_saves.hpp that fails names the saves that led there, and the same saves lead
// there again: what a report of one is worth.
#include "random_saves.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

TEST(SaveEquivalence, VersionedHeadSeeds) {
    using Saves = test::RandomSaves;
    const test::Project files{{"helper.ts", "export function help() {}\n"},
                              {"provider.ts", "export function pay() {}\n"},
                              {"reader.ts", "import { pay } from './provider';\npay();\n"}};
    const test::SaveReplay pinned{
        {{"provider.ts", 16, "pay", "payz"}, {"helper.ts", 16, "help", "helpz"}},
        {{"provider.ts", 16, "payz", "payzz"}},
        {{"helper.ts", 16, "helpz", "helpzz"}}};
    for (const auto start : {test::Start::extracted, test::Start::restored}) {
        Saves run(files, 7U, start, Saves::Version::v2), replay(files, 0U, start);
        for (const int edits : {2, 1, 1}) {
            ASSERT_EQ(run.step(edits), "");
            ASSERT_EQ(replay.replay_save(run.replay().back()), std::optional<std::string>{""});
            EXPECT_EQ(run.edges(), replay.edges());
        }
        EXPECT_EQ(run.replay(), pinned);
        EXPECT_EQ(run.text("reader.ts"), files.at("reader.ts"));
    }
}

TEST(SaveEquivalence, LegacySeed) {
    test::RandomSaves legacy({{"a.ts", "function pay() {}\n"}}, 4U, test::Start::extracted);
    ASSERT_EQ(legacy.step(), "");
    EXPECT_EQ(legacy.text("a.ts"), "// a remark 773\nfunction pay() {}\n");
}

} // namespace
