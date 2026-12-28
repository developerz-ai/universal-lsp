// Build files as somebody else wrote them: nested or repeated far past what a
// tool would write. What they steer is imports, so all they may cost is imports.
#include "analysis/resolve/project_config.hpp"
#include "small_stack.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

std::string repeated(std::string_view unit, std::size_t times) {
    std::string out;
    for (std::size_t i = 0; i < times; ++i) {
        out += unit;
    }
    return out;
}

TEST(ProjectConfig, ExportConditionsNameTheirFirstTarget) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("p/package.json", R"({"name": "p", "exports": {
        "import": {"node": {"default": "./src/index.js"}}}})"));
    const auto* pkg = config.package_named("p");
    ASSERT_NE(pkg, nullptr);
    ASSERT_EQ(pkg->exports.size(), 1U);
    ASSERT_EQ(pkg->exports[0].targets.size(), 1U);
    EXPECT_EQ(pkg->exports[0].targets[0].path, "p/src/index.js");
    EXPECT_TRUE(pkg->exports[0].targets[0].conditions.empty());
}

TEST(ProjectConfig, ExportConditionsOfItsOwnAreTold) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("p/package.json", R"({"name": "p", "exports": {
        "./*": "./src/*.js",
        "./sub/*": {"browser": {"import": "./web/*.js"}, "types": "./types/*.d.ts"},
        "./sub/a": "./a.js"}})"));
    const auto& exports = config.package_named("p")->exports;
    ASSERT_EQ(exports.size(), 3U);
    EXPECT_EQ(exports[0].name, "./sub/a");
    EXPECT_EQ(exports[1].name, "./sub/*");
    EXPECT_EQ(exports[2].name, "./*");
    ASSERT_EQ(exports[1].targets.size(), 2U);
    EXPECT_EQ(exports[1].targets[0].path, "p/web/*.js");
    EXPECT_EQ(exports[1].targets[0].conditions, std::vector<std::string>{"browser"});
    EXPECT_EQ(exports[1].targets[1].path, "p/types/*.d.ts");
}

TEST(ProjectConfig, EveryConditionAroundATargetIsKept) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("p/package.json", R"({"name": "p", "exports": {
        "dev": {"import": {"browser": "./web.ts"}, "default": "./server.ts"}}})"));
    const auto& targets = config.package_named("p")->exports.at(0).targets;
    using Conditions = std::vector<std::string>;
    ASSERT_EQ(targets.size(), 2U);
    EXPECT_EQ(targets[0].path, "p/web.ts");
    EXPECT_EQ(targets[0].conditions, (Conditions{"dev", "browser"}));
    EXPECT_EQ(targets[1].path, "p/server.ts");
    EXPECT_EQ(targets[1].conditions, Conditions{"dev"});
}

// Each target is tried for each import of the name. Those under the fewest conditions of the
// project's own stay: what every project may take is the last to go.
TEST(ProjectConfig, TheTargetsOfAnExportAreCapped) {
    ProjectConfig config("/ws");
    std::string many;
    for (int i = 0; i < 5000; ++i) {
        const auto n = std::to_string(i);
        many += (i == 0 ? "\"c" : ", \"c") + n + "\": \"./f" + n + ".js\"";
    }
    many += R"(, "default": "./all.js")";
    ASSERT_TRUE(config.set("package.json", R"({"name": "p", "exports": {)" + many + "}}"));
    ASSERT_EQ(config.package_named("p")->exports.size(), 1U);
    const auto& targets = config.package_named("p")->exports[0].targets;
    ASSERT_EQ(targets.size(), 32U);
    EXPECT_EQ(targets[30].path, "f30.js");
    EXPECT_EQ(targets[31].path, "all.js");
}

TEST(ProjectConfig, ExportConditionsNestedWithoutEndNameNoTarget) {
    test::on_a_stack_of(std::size_t{1} << 20U, [] {
        ProjectConfig config("/ws");
        constexpr std::size_t depth = 200'000;
        for (const std::string& exports :
             {repeated(R"({"source":)", depth) + R"("./x.js")" + repeated("}", depth),
              R"({"./sub":)" + repeated(R"({"import":)", depth) + "{}" + repeated("}", depth) +
                  "}"}) {
            ASSERT_TRUE(config.set("package.json", R"({"name": "p", "exports": )" + exports + "}"));
            EXPECT_TRUE(config.package_named("p")->exports.empty());
        }
    });
}

TEST(ProjectConfig, AHeaderBorrowsEachIncludeDirectoryOnce) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws", "file": "a.c", "command": "cc -Iinc -I lib -c a.c"},
        {"directory": "/ws", "file": "b.c", "arguments": ["cc", "-Ilib", "-Iother", "-c", "b.c"]},
        {"directory": "/ws", "file": "a.c", "command": "cc -Ilate -c a.c"}])"));
    ASSERT_TRUE(config.set("sub/compile_commands.json", R"([
        {"directory": "/ws", "file": "sub/c.c", "command": "cc -Iinc -Isub/inc -c sub/c.c"}])"));
    using Dirs = std::vector<std::string>;
    EXPECT_EQ(config.include_dirs_for("a.c"), (Dirs{"inc", "lib"}));
    EXPECT_EQ(config.include_dirs_for("b.c"), (Dirs{"lib", "other"}));
    EXPECT_EQ(config.include_dirs_for("a.h"), (Dirs{"inc", "lib", "other", "late", "sub/inc"}));
    config.remove("compile_commands.json");
    EXPECT_EQ(config.include_dirs_for("a.h"), (Dirs{"inc", "sub/inc"}));
}

// Each is tried for each include: 40 000 of them took a minute for 200 small files.
TEST(ProjectConfig, IncludeDirectoriesAreCapped) {
    ProjectConfig config("/ws");
    std::string db = "[";
    std::string own = "cc";
    for (int i = 0; i < 5000; ++i) {
        const std::string n = std::to_string(i);
        db += R"({"directory": "/ws", "file": "f)" + n + R"(.c", "command": "cc -Id)" + n + "\"},";
        own += " -Io" + n;
    }
    db += R"({"directory": "/ws", "file": "own.c", "command": ")" + own + "\"}]";
    ASSERT_TRUE(config.set("compile_commands.json", db));
    EXPECT_EQ(config.include_dirs_for("a.h").size(), ProjectConfig::max_include_dirs);
    EXPECT_EQ(config.include_dirs_for("own.c").size(), ProjectConfig::max_include_dirs);
    EXPECT_EQ(config.include_dirs_for("f4999.c"), std::vector<std::string>{"d4999"});
}

} // namespace
} // namespace ulsp::analysis::resolve
