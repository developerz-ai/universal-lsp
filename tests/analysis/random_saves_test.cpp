// Invalidation, checked whole: random edits to every language's resolve
// fixture, and the updated graph compared with a fresh one after each. The
// same seeds give the same edits, so a failure here repeats; the message names
// the edit and the first answers that differ.
#include "random_saves.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace ulsp::analysis;
namespace fs = std::filesystem;

class RandomSaves : public testing::TestWithParam<std::tuple<std::string, std::uint32_t>> {};

TEST_P(RandomSaves, LeaveWhatAFreshGraphSays) {
    const auto& [language, seed] = GetParam();
    const auto project = test::read_tree(fs::path(ULSP_ANALYSIS_FIXTURES) / language / "resolve");
    test::RandomSaves saves(project, seed);
    ASSERT_TRUE(saves.any()) << language << " has no source file";
    int resolved_nothing = 0;
    for (int edit = 0; edit < 60; ++edit) {
        const auto before = saves.files_resolved();
        const auto wrong = saves.step();
        ASSERT_EQ(wrong, "") << "seed " << seed << ", edit " << edit;
        resolved_nothing += saves.only_shifted() && saves.files_resolved() == before ? 1 : 0;
    }
    // A shifted file resolves nothing, or the test no longer covers that path.
    // An edit that changed no text, or an import, does not show it.
    EXPECT_GT(resolved_nothing, 0);
}

// A `.h` goes from C to C++ and back as its text does, its names and the
// edges to them with it, whoever includes it.
TEST(RandomSavesOfHeaders, ChangeLanguageAndLeaveWhatAFreshGraphSays) {
    const test::Project project{
        {"include/shape.h", "struct shape { int sides; };\nint area(struct shape *s);\n"
                            "int scale(int n);\n"},
        {"include/box.h", "#include \"shape.h\"\nnamespace box {\nclass Box {\npublic:\n"
                          "  int area() const;\n  int grow(int by) { return scale(by); }\n};\n}\n"},
        {"src/shape.c", "#include \"../include/shape.h\"\nint scale(int n) { return n; }\n"
                        "int area(struct shape *s) { return scale(s->sides); }\n"},
        {"src/box.cpp", "#include \"../include/box.h\"\nnamespace box {\n"
                        "int Box::area() const { return scale(2); }\n}\n"
                        "int use() { box::Box b; return b.grow(1) + b.area(); }\n"}};
    for (std::uint32_t seed = 1; seed <= 12; ++seed) {
        test::RandomSaves saves(project, seed);
        for (int edit = 0; edit < 60; ++edit) {
            ASSERT_EQ(saves.step(), "") << "seed " << seed << ", edit " << edit;
        }
    }
}

std::vector<std::string> languages() {
    std::vector<std::string> out;
    for (const auto& entry : fs::directory_iterator(ULSP_ANALYSIS_FIXTURES)) {
        if (fs::is_directory(entry.path() / "resolve")) {
            out.push_back(entry.path().filename().string());
        }
    }
    std::ranges::sort(out);
    return out;
}

INSTANTIATE_TEST_SUITE_P(Languages, RandomSaves,
                         testing::Combine(testing::ValuesIn(languages()),
                                          testing::Values(1U, 2U, 3U, 4U)),
                         [](const auto& param) {
                             return std::get<0>(param.param) + "_seed" +
                                    std::to_string(std::get<1>(param.param));
                         });

} // namespace
