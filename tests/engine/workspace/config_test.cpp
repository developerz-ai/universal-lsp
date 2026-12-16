#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/workspace/config.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>

namespace {

using namespace std::chrono_literals;
using ulsp::core::ConfigError;
using ulsp::workspace::Config;

std::string error_of(std::string_view text) {
    try {
        static_cast<void>(Config::parse(text, "ulsp.toml", ""));
    } catch (const ConfigError& e) {
        return e.what();
    }
    return "<no error>";
}

TEST(EngineConfig, DefaultsExcludeDependencyAndBuildDirectories) {
    const Config config;
    for (const char* dir : {"node_modules", "vendor", "dist", "build", "target", ".venv", "Pods",
                            ".next", ".git", ".ulsp", ".codegraph", "a/b/node_modules"}) {
        EXPECT_EQ(config.excluded(dir, true), true) << dir;
    }
    EXPECT_EQ(config.excluded(".git", false), true) << "a worktree's .git is a file";
    EXPECT_EQ(config.excluded("build", false), std::nullopt) << "dir-only: a file named build";
    EXPECT_EQ(config.excluded("src", true), std::nullopt);
    EXPECT_TRUE(config.wants_file("src/a.c"));
    EXPECT_EQ(config.debounce().quiet, 2500ms);
    EXPECT_EQ(config.debounce().max_wait, 10000ms);
}

TEST(EngineConfig, DefaultsExcludeWhatAnEditorLeavesBesideAFile) {
    const Config config;
    for (const char* file : {".a.c.swp", "src/.b.ts.swo", "a.c~", "src/deep/notes.md~", ".#a.c",
                             "src/.#b.ts", "4913", "src/4913"}) {
        EXPECT_EQ(config.excluded(file, false), true) << file;
    }
    for (const char* file : {"a.swpx", "swp", "a~b.c", "#a.c", "49130", "x4913", "a.c"}) {
        EXPECT_EQ(config.excluded(file, false), std::nullopt) << file;
    }
    const Config back = Config::parse("[index]\nexclude = [\"!*.swp\"]\n", "ulsp.toml", "");
    EXPECT_EQ(back.excluded(".a.c.swp", false), false) << "config can bring one back";
}

TEST(EngineConfig, DefaultsExcludeVendoredAndGeneratedTrees) {
    const Config config;
    for (const char* dir :
         {"third_party", "vendor", "external", "extern", "deps", ".yarn", "bower_components",
          "Pods", "Carthage", "generated", "__generated__", "a/b/third_party"}) {
        EXPECT_EQ(config.excluded(dir, true), true) << dir;
    }
}

TEST(EngineConfig, GitattributesLinguistVendoredAndGeneratedAreExcluded) {
    const Config config = Config::parse("", "ulsp.toml", "",
                                        "# comment\n"
                                        "libs/** linguist-vendored\n"
                                        "*.pb.go linguist-generated=true\n"
                                        "api/gen.ts -diff linguist-generated\n"
                                        "libs/ours/** -linguist-vendored\n"
                                        "docs/** linguist-documentation\n"
                                        "*.sh text eol=lf\n");
    EXPECT_EQ(config.excluded("libs/x/a.c", false), true);
    EXPECT_EQ(config.excluded("pkg/api.pb.go", false), true);
    EXPECT_EQ(config.excluded("api/gen.ts", false), true);
    EXPECT_EQ(config.excluded("libs/ours/a.c", false), false) << "unset re-includes";
    EXPECT_EQ(config.excluded("docs/a.md", false), std::nullopt);
    EXPECT_EQ(config.excluded("run.sh", false), std::nullopt);
}

TEST(EngineConfig, ConfigReincludesVendoredCode) {
    const Config config = Config::parse("[index]\nexclude = [\"!third_party/\", \"!libs/**\"]\n",
                                        "ulsp.toml", "", "libs/** linguist-vendored\n");
    EXPECT_EQ(config.excluded("third_party", true), false);
    EXPECT_EQ(config.excluded("libs/x/a.c", false), false);
}

TEST(EngineConfig, LoadReadsGitattributes) {
    const ulsp::test::TempDir dir;
    dir.write(".gitattributes", "blob/** linguist-vendored\n");
    const Config config = Config::load(dir.path(), "");
    EXPECT_EQ(config.excluded("blob/a.js", false), true);
}

TEST(EngineConfig, WatchDefaultsMatchTheDebouncerAndOverridesStillWork) {
    const Config defaults = Config::parse("", "ulsp.toml", "");
    EXPECT_EQ(defaults.debounce().quiet, 2500ms);
    EXPECT_EQ(defaults.debounce().max_wait, 10000ms);

    const Config overridden =
        Config::parse("[watch]\nquiet_ms = 50\nmax_wait_ms = 2000\n", "ulsp.toml", "");
    EXPECT_EQ(overridden.debounce().quiet, 50ms);
    EXPECT_EQ(overridden.debounce().max_wait, 2000ms);
}

TEST(EngineConfig, FullSchema) {
    const Config config = Config::parse(R"(
[index]
include = ["src/", "tools/*.py"]
exclude = ["**/fixtures/", "!build/"]
extensions = [".c", ".py"]
deprioritize = ["src/gen/"]

[languages]
"*.h" = "cpp"
"src/legacy/*.h" = "c"

[watch]
quiet_ms = 50
max_wait_ms = 2000
)",
                                        "ulsp.toml", "");
    EXPECT_EQ(config.excluded("src/fixtures", true), true);
    EXPECT_EQ(config.excluded("build", true), false) << "'!' re-includes a default";
    EXPECT_EQ(config.excluded("node_modules", true), true);
    EXPECT_TRUE(config.wants_file("src/a/b.c"));
    EXPECT_TRUE(config.wants_file("tools/x.py"));
    EXPECT_FALSE(config.wants_file("tools/deep/x.py"));
    EXPECT_FALSE(config.wants_file("src/a.rs")) << "extension filter";
    EXPECT_FALSE(config.wants_file("docs/a.c")) << "include filter";
    EXPECT_TRUE(config.deprioritized("src/gen/x.c"));
    EXPECT_FALSE(config.deprioritized("src/x.c"));
    EXPECT_EQ(config.language("include/a.h"), "cpp");
    EXPECT_EQ(config.language("src/legacy/a.h"), "c") << "last matching override wins";
    EXPECT_EQ(config.language("a.c"), "");
    EXPECT_EQ(config.debounce().quiet.count(), 50);
    EXPECT_EQ(config.debounce().max_wait.count(), 2000);
}

TEST(EngineConfig, PatternsAnchorAtTheWorkspaceRootInsideALargerRepo) {
    const Config config = Config::parse("[index]\nexclude = [\"/gen/\"]\n", "t", "pkg/");
    EXPECT_EQ(config.excluded("pkg/gen", true), true);
    EXPECT_EQ(config.excluded("gen", true), std::nullopt);
}

TEST(EngineConfig, InvalidConfigThrowsNamingLineKeyAndFix) {
    EXPECT_NE(error_of("[index]\nexclud = []\n").find("ulsp.toml:2: unknown key 'index.exclud'"),
              std::string::npos);
    EXPECT_NE(error_of("[index]\nexclud = []\n").find("known keys in [index]: include, exclude"),
              std::string::npos);
    EXPECT_NE(error_of("[indx]\n").find("ulsp.toml:1: unknown table [indx]"), std::string::npos);
    EXPECT_NE(error_of("k = 1\n").find("outside any table"), std::string::npos);
    EXPECT_NE(error_of("[index]\nexclude = \"a\"\n")
                  .find("index.exclude is string, expected an array of strings"),
              std::string::npos);
    EXPECT_NE(error_of("[watch]\nquiet_ms = 0\n").find("watch.quiet_ms = 0 is out of range"),
              std::string::npos);
    EXPECT_NE(error_of("[watch]\nquiet_ms = 500\nmax_wait_ms = 100\n")
                  .find("ulsp.toml:3: watch.max_wait_ms (100) is below watch.quiet_ms (500)"),
              std::string::npos);
    EXPECT_NE(error_of("[index]\nextensions = [\"rs\"]\n").find("is not an extension"),
              std::string::npos);
    EXPECT_NE(error_of("[index]\ninclude = [\"!src\"]\n").find("not a positive pattern"),
              std::string::npos);
    EXPECT_NE(error_of("[languages]\n\"*.h\" = \"C++ please\"\n").find("is not a language id"),
              std::string::npos);
    EXPECT_NE(error_of("[languages]\n\"*.h\" = 3\n").find("expected a string"), std::string::npos);
    EXPECT_NE(error_of("[index]\nexclude = [\"\"]\n").find("empty or a comment"),
              std::string::npos);
    EXPECT_NE(error_of("[index]\nexclud = []\n").find("docs/engine/config.md"), std::string::npos);
}

TEST(EngineConfig, LoadsUlspTomlOrLocalConfigButNotBoth) {
    const ulsp::test::TempDir dir;
    EXPECT_EQ(Config::load(dir.path(), "").debounce().quiet, 2500ms) << "no file: defaults";

    dir.write("ulsp.toml", "[watch]\nquiet_ms = 10\n");
    EXPECT_EQ(Config::load(dir.path(), "").debounce().quiet.count(), 10);

    std::filesystem::create_directories(dir.path() / ".ulsp");
    dir.write(".ulsp/config.toml", "[watch]\nquiet_ms = 20\n");
    EXPECT_THROW(static_cast<void>(Config::load(dir.path(), "")), ConfigError);

    std::filesystem::remove(dir.path() / "ulsp.toml");
    EXPECT_EQ(Config::load(dir.path(), "").debounce().quiet.count(), 20);
}

TEST(EngineConfig, LoadErrorsNameTheFile) {
    const ulsp::test::TempDir dir;
    dir.write("ulsp.toml", "[watch]\nbogus = 1\n");
    try {
        static_cast<void>(Config::load(dir.path(), ""));
        FAIL() << "expected ConfigError";
    } catch (const ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("ulsp.toml:2: unknown key 'watch.bogus'"),
                  std::string::npos)
            << e.what();
    }
}

TEST(EngineConfig, LayersDeclareWhoMayDependOnWhom) {
    const Config config = Config::parse("[layers.ui]\n"
                                        "paths = [\"src/ui/\", \"src/app.ts\"]\n"
                                        "may_use = [\"domain\"]\n"
                                        "[layers.domain]\n"
                                        "paths = [\"src/\"]\n",
                                        "ulsp.toml", "sub/");
    ASSERT_EQ(config.layers().size(), 2U);
    EXPECT_EQ(config.layers()[0].name, "ui") << "file order, not alphabetical";
    EXPECT_EQ(config.layers()[1].name, "domain");
    EXPECT_EQ(config.layers()[0].may_use, std::vector<std::string>{"domain"});
    // Workspace-relative paths, whatever the git root prefix; the first declared match wins.
    ASSERT_NE(config.layer_of("src/ui/button.ts"), nullptr);
    EXPECT_EQ(config.layer_of("src/ui/button.ts")->name, "ui");
    EXPECT_EQ(config.layer_of("src/app.ts")->name, "ui");
    EXPECT_EQ(config.layer_of("src/core.ts")->name, "domain");
    EXPECT_EQ(config.layer_of("tools/x.ts"), nullptr);
    EXPECT_TRUE(Config().layers().empty());
}

TEST(EngineConfig, LayerMistakesFailLoudly) {
    EXPECT_NE(error_of("[layers.ui]\nmay_use = []\n").find("layers.ui has no paths"),
              std::string::npos);
    EXPECT_NE(error_of("[layers.ui]\npaths = [\"src/\"]\nmay_use = [\"nope\"]\n")
                  .find("layers.ui.may_use names 'nope', which is not a declared layer"),
              std::string::npos);
    EXPECT_NE(error_of("[layers.ui]\npaths = [\"src/\"]\nbogus = []\n")
                  .find("unknown key 'layers.ui.bogus'"),
              std::string::npos);
    EXPECT_NE(error_of("[layers.ui]\npaths = [\"!src/\"]\n").find("not a positive pattern"),
              std::string::npos);
    EXPECT_NE(error_of("[layers]\nui = [\"src/\"]\n").find("[layers.<name>]"), std::string::npos);
}

} // namespace
