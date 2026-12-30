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

using Tried = std::vector<std::pair<std::string, std::ptrdiff_t>>;

/// The files of `name` in the order in which a project that names `conditions` tries them, each
/// with the number of its conditions that it does not name.
Tried tried(const PackageName& name, const std::vector<std::string>& conditions = {}) {
    Tried out;
    for (const auto& [file, unmet] : choices(name, conditions)) {
        out.emplace_back(file->path, unmet);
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
    EXPECT_EQ(tried(pkg->exports[0]), (Tried{{"p/src/index.js", 0}}));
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
    EXPECT_EQ(tried(exports[1]), (Tried{{"p/types/*.d.ts", 0}, {"p/web/*.js", 1}}));
    EXPECT_EQ(tried(exports[1], {"browser"}), (Tried{{"p/web/*.js", 0}, {"p/types/*.d.ts", 0}}));
}

TEST(ProjectConfig, TheConditionsOfAProjectAreSorted) { // `choices` looks each one up
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set(
        "tsconfig.json", R"({"compilerOptions": {"customConditions": ["dev", "browser", "a"]}})"));
    const auto conditions = config.import_rules_for("src/a.ts").conditions;
    EXPECT_EQ(std::vector(conditions.begin(), conditions.end()),
              (std::vector<std::string>{"a", "browser", "dev"}));
}

TEST(ProjectConfig, EveryConditionAroundATargetIsKept) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("p/package.json", R"({"name": "p", "exports": {
        "dev": {"import": {"browser": "./web.ts"}, "default": "./server.ts"}}})"));
    const auto& name = config.package_named("p")->exports.at(0);
    EXPECT_EQ(tried(name), (Tried{{"p/server.ts", 1}, {"p/web.ts", 2}}));
    EXPECT_EQ(tried(name, {"browser"}), (Tried{{"p/web.ts", 1}, {"p/server.ts", 1}}));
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
    const auto targets = tried(config.package_named("p")->exports[0]);
    ASSERT_EQ(targets.size(), 32U);
    EXPECT_EQ(targets[0].first, "all.js");
    EXPECT_EQ(targets[31].first, "f30.js");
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

// What a package closes is told from what is not read, and from a package without `exports`.
TEST(ProjectConfig, NamesThatAPackageCloses) {
    const auto closed = [](const std::string& fields) {
        ProjectConfig config("/ws");
        EXPECT_TRUE(config.set("package.json", R"({"name": "p", )" + fields + "}"));
        return config.package_named("p")->closed;
    };
    using Names = std::vector<std::string>;
    EXPECT_EQ(closed(R"("exports": {"./*": "./src/*.js", "./internal/*": null})"),
              Names{"./internal/*"});
    EXPECT_EQ(closed(R"("imports": {"#db": {"node": null, "default": null}})"), Names{"#db"});
    EXPECT_EQ(closed(R"("exports": {"./a": {"node": "./a.js", "default": null}})"), Names{});
    EXPECT_EQ(closed(R"("exports": null)"), Names{});
    EXPECT_EQ(closed(R"("main": "a.js")"), Names{});
}

TEST(ProjectConfig, WhereAPathIsWrittenWithItsEnding) {
    const auto whole = [](const std::string& options) {
        ProjectConfig config("/ws");
        EXPECT_TRUE(config.set("tsconfig.json", R"({"compilerOptions": {)" + options + "}}"));
        return config.takes_whole_paths("src/a.ts");
    };
    EXPECT_TRUE(whole(R"("module": "NodeNext")"));
    EXPECT_TRUE(whole(R"("moduleResolution": "node16")"));
    EXPECT_TRUE(whole(R"("module": "node18")"));
    EXPECT_FALSE(whole(R"("moduleResolution": "node10")"));
    EXPECT_FALSE(whole(R"("moduleResolution": "node")"));
    EXPECT_FALSE(whole(R"("module": "nodenext", "moduleResolution": "bundler")"));
    EXPECT_FALSE(whole(""));

    ProjectConfig config("/ws");
    EXPECT_FALSE(config.takes_whole_paths("a.ts"));
    ASSERT_TRUE(config.set("tsconfig.json", R"({"compilerOptions": {"module": "nodenext"}})"));
    ASSERT_TRUE(config.set("app/tsconfig.json", R"({"extends": "../tsconfig.json"})"));
    EXPECT_TRUE(config.takes_whole_paths("app/src/a.ts"));
    ASSERT_TRUE(config.set("web/tsconfig.json", R"({"extends": "./tsconfig.json"})")); // itself
    EXPECT_FALSE(config.takes_whole_paths("web/a.ts"));
}

} // namespace
} // namespace ulsp::analysis::resolve
