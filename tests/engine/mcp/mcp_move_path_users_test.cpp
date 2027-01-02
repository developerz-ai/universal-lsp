#include "moved_files.hpp"

namespace ulsp::test {
namespace {

class MovePathUsers : public FileMoves {};

constexpr auto kApply = R"(,"apply":true)";

TEST_F(MovePathUsers, ExplicitPathsFollowTheMove) {
    const std::map<std::string, std::string> files{
        {"src/till.ts", "export const till = 1;\n"},
        {"tsconfig.json", "{\"extends\":\"./tsconfig.base.json\",\"references\":[{\"path\":\"./src/"
                          "project.json\"}]}\n"},
        {"tsconfig.base.json", "{\"compilerOptions\":{\"paths\":{\"@s/*\":[\"./src/*\"]}}}\n"},
        {"src/project.json", "{}\n"},
        {"main.ts", "import { till } from '@s/till';\n"},
        {"justfile", "run:\n    node ./src/till.ts # ./src/till.ts\n"},
        {"Procfile", "web: node ./src/till.ts # keep ./src/till.ts\n"},
        {"setup.cfg", "[metadata]\nlong_description = file: src/till.ts\n"},
        {".github/CODEOWNERS", "/src/till.ts @owner\n# /src/till.ts @other\n"},
    };
    write_only(files);
    start();
    const auto preview = move("src", "lib");
    ASSERT_TRUE(preview.text.starts_with("status: preview\n")) << preview.text;
    EXPECT_NE(preview.text.find("./lib/project.json"), std::string::npos);
    expect_all(files, preview.text);
    const auto result = move("src", "lib", kApply);
    ASSERT_TRUE(result.text.starts_with("status: applied\n")) << result.text;
    auto expected = files;
    expected.erase("src/till.ts");
    expected.erase("src/project.json");
    expected["lib/till.ts"] = files.at("src/till.ts");
    expected["lib/project.json"] = "{}\n";
    expected["tsconfig.json"] =
        "{\"extends\":\"./tsconfig.base.json\",\"references\":[{\"path\":\"./lib/"
        "project.json\"}]}\n";
    expected["tsconfig.base.json"] = "{\"compilerOptions\":{\"paths\":{\"@s/*\":[\"./lib/*\"]}}}\n";
    expected["justfile"] = "run:\n    node ./lib/till.ts # ./src/till.ts\n";
    expected["Procfile"] = "web: node ./lib/till.ts # keep ./src/till.ts\n";
    expected["setup.cfg"] = "[metadata]\nlong_description = file: lib/till.ts\n";
    expected[".github/CODEOWNERS"] = "/lib/till.ts @owner\n# /src/till.ts @other\n";
    expect_all(expected, result.text);
    EXPECT_FALSE(fs::exists(repo() / "src"));
}

TEST_F(MovePathUsers, RelevantShellSyntaxBlocksTheMove) {
    const std::map<std::string, std::string> files{
        {"src/till.ts", "export {};\n"},
        {"Procfile", "web: node ./src/till.ts && echo done\n"},
    };
    write_only(files);
    start();
    const auto result = move("src/till.ts", "lib/till.ts", kApply);
    EXPECT_TRUE(result.text.starts_with("status: refused\n")) << result.text;
    EXPECT_NE(result.text.find("Procfile:1"), std::string::npos) << result.text;
    expect_all(files, result.text);
}

TEST_F(MovePathUsers, CustomExtendsTargetMoves) {
    const std::string base = R"({"compilerOptions":{"paths":{"@s/*":["./src/*"]}}})";
    const std::map<std::string, std::string> files{
        {"tsconfig.json", "{\n  \"extends\": \"./config/base\", // keep ./config/base\n}\n"},
        {"config/base.json", base},
        {"config/tsconfig.json", "{}"},
        {"config/src/till.ts", "export const till = 1;\n"},
        {"main.ts", "import { till } from '@s/till';\n"},
    };
    write_only(files);
    start();
    const auto result = move("config", "settings", kApply);
    ASSERT_TRUE(result.text.starts_with("status: applied\n")) << result.text;
    expect_all({{"tsconfig.json",
                 "{\n  \"extends\": \"./settings/base.json\", // keep ./config/base\n}\n"},
                {"settings/base.json", base},
                {"settings/tsconfig.json", "{}"},
                {"settings/src/till.ts", files.at("config/src/till.ts")},
                {"main.ts", files.at("main.ts")}},
               result.text);
    EXPECT_FALSE(fs::exists(repo() / "config"));
}

TEST_F(MovePathUsers, RelevantUnsupportedPathSyntaxBlocksWrites) {
    const std::map<std::string, std::string> files{
        {"src/just.ts", "export {};\n"},
        {"src/proc.ts", "export {};\n"},
        {"src/ini.ts", "export {};\n"},
        {"src/owned.ts", "export {};\n"},
        {"src/plain.ts", "export {};\n"},
        {"justfile", "run:\n    node ./src/\"just.ts\"\n    echo plain.ts\n"},
        {"Procfile", "web: NODE_ENV=prod node \"$PWD/src/proc.ts\"\n"},
        {"setup.cfg", "[metadata]\nlong_description = file:\n    src/ini.ts\n"},
        {".github/CODEOWNERS", "owned.ts @owner\n/unused/ @other\n"},
    };
    write_only(files);
    start();
    const std::map<std::string, std::string> blockers{{"just", "justfile:2"},
                                                      {"proc", "Procfile:1"},
                                                      {"ini", "setup.cfg:3"},
                                                      {"owned", ".github/CODEOWNERS:1"}};
    for (const auto& [name, location] : blockers) {
        const auto to = "lib/renamed-" + name + ".ts";
        const auto result = move("src/" + name + ".ts", to, kApply);
        EXPECT_TRUE(result.text.starts_with("status: refused\n")) << result.text;
        EXPECT_NE(result.text.find(location), std::string::npos) << result.text;
        expect_all(files, result.text);
        EXPECT_FALSE(fs::exists(repo() / to));
    }
    const auto crossed = move("src/plain.ts", "unused/plain.ts", kApply);
    EXPECT_TRUE(crossed.text.starts_with("status: refused\n")) << crossed.text;
    EXPECT_NE(crossed.text.find(".github/CODEOWNERS:2"), std::string::npos) << crossed.text;
    expect_all(files, crossed.text);
    const auto unrelated = move("src/plain.ts", "lib/plain.ts", kApply);
    ASSERT_TRUE(unrelated.text.starts_with("status: applied\n")) << unrelated.text;
    auto expected = files;
    expected["lib/plain.ts"] = expected.at("src/plain.ts");
    expected.erase("src/plain.ts");
    expect_all(expected, unrelated.text);
    EXPECT_FALSE(fs::exists(repo() / "src/plain.ts"));
}

TEST_F(MovePathUsers, DestinationCannotShadowAnUnchangedReference) {
    const std::map<std::string, std::string> files{
        {"tsconfig.json", R"({"references":[{"path":"./config/base"}]})"},
        {"config/base/tsconfig.json", "{}"},
        {"incoming/base.json", "{}\n"},
    };
    write_only(files);
    start();
    const auto result = move("incoming", "config", kApply);
    EXPECT_TRUE(result.text.starts_with("status: refused\n")) << result.text;
    EXPECT_NE(result.text.find("tsconfig.json:1"), std::string::npos) << result.text;
    expect_all(files, result.text);
    EXPECT_FALSE(fs::exists(repo() / "config/base.json"));
}

} // namespace
} // namespace ulsp::test
