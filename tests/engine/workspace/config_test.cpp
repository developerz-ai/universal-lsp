#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/workspace/config.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/left_out.hpp"
#include "git_index_writer.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace {

using ulsp::core::ConfigError;
using namespace ulsp::workspace;

std::string error_of(std::string_view text) {
    try {
        static_cast<void>(Config::parse(text, "ulsp.toml", ""));
    } catch (const ConfigError& e) {
        return e.what();
    }
    return "<no error>";
}

/// The verdict where git ignores nothing.
Verdict verdict(const Config& config, std::string_view path, bool is_dir,
                const TrackedFiles& tracked = {}) {
    return config.verdict(nullptr, tracked, path, is_dir);
}

const std::vector<const char*> tools = {
    "node_modules", "bower_components", "Pods", "Carthage", ".yarn", ".venv",
    ".next",        "__pycache__"};
const std::vector<const char*> guesses = {"deps",     "generated", "__generated__", "dist",
                                          "build",    "target",    "vendor",        "third_party",
                                          "external", "extern"};

/// `count` files of one directory.
std::vector<std::string> files_in(const std::string& dir, std::size_t count) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < count; ++i) {
        out.push_back(dir + "/f" + std::to_string(i) + ".c");
    }
    return out;
}

TEST(EngineConfig, WhatIsNeverSourceIsIgnoredWhateverGitTracks) {
    const Config config;
    for (const char* dir : {".git", ".ulsp", ".codegraph", ".hg", "a/.svn"}) {
        const auto tracked = ulsp::test::tracked({std::string(dir) + "/a.c"});
        EXPECT_EQ(verdict(config, dir, true, tracked), Verdict::ignored) << dir;
    }
    EXPECT_EQ(verdict(config, ".git", false), Verdict::ignored) << "a worktree's .git is a file";
    EXPECT_EQ(verdict(config, "src", true), Verdict::take);
    EXPECT_TRUE(config.wants_file("src/a.c"));
    EXPECT_EQ(config.debounce().quiet.count(), 2500);
    EXPECT_EQ(config.debounce().max_wait.count(), 10'000);
}

TEST(EngineConfig, WhatAnEditorLeavesBesideAFileIsIgnored) {
    const Config config;
    for (const char* file : {".a.c.swp", "src/.b.ts.swo", "a.c~", "src/deep/notes.md~", ".#a.c",
                             "src/.#b.ts", "4913", "src/4913"}) {
        EXPECT_EQ(verdict(config, file, false), Verdict::ignored) << file;
    }
    for (const char* file : {"a.swpx", "swp", "a~b.c", "#a.c", "49130", "x4913", "a.c"}) {
        EXPECT_EQ(verdict(config, file, false), Verdict::take) << file;
    }
    const Config back = Config::parse("[index]\nexclude = [\"!*.swp\"]\n", "ulsp.toml", "");
    EXPECT_EQ(verdict(back, ".a.c.swp", false), Verdict::take) << "config can bring one back";
}

// A directory's name is a guess, what git tracks is a fact (ADR 0031).
TEST(EngineConfig, ADirectoryNamedLikeOutputIsLeftOutOnlyWhileGitTracksNothingInIt) {
    const Config config;
    for (const std::string name : guesses) {
        const std::string dir = "src/" + name;
        EXPECT_EQ(verdict(config, dir, true), Verdict::left_out) << dir;
        EXPECT_EQ(verdict(config, dir, true, ulsp::test::tracked({dir + "/a.ts"})), Verdict::take)
            << dir;
        EXPECT_EQ(verdict(config, dir, true, ulsp::test::tracked({name + "/a.ts", dir + ".ts"})),
                  Verdict::left_out)
            << dir << ": another directory of that name";
        EXPECT_EQ(verdict(config, dir, false), Verdict::take) << "a file named " << name;
    }
}

TEST(EngineConfig, AToolsOwnDirectoryIsLeftOutEvenWhenItIsCommitted) {
    const Config config;
    for (const std::string name : tools) {
        const std::string dir = "a/b/" + name;
        EXPECT_EQ(verdict(config, dir, true, ulsp::test::tracked({dir + "/x.js"})),
                  Verdict::left_out)
            << dir;
    }
}

// Small ones are written by hand as often as not and cost nothing; a large one is a copy
// of somebody's project, and the watches and rankings pay for it.
TEST(EngineConfig, ACommittedCopyIsLeftOutOnceItIsLarge) {
    const Config config;
    for (const std::string name : {"vendor", "third_party", "external", "extern"}) {
        const std::string dir = "lib/" + name;
        EXPECT_EQ(verdict(config, dir, true, ulsp::test::tracked(files_in(dir, max_copied_files))),
                  Verdict::take)
            << dir;
        EXPECT_EQ(
            verdict(config, dir, true, ulsp::test::tracked(files_in(dir, max_copied_files + 1))),
            Verdict::left_out)
            << dir;
    }
    EXPECT_EQ(verdict(config, "src/deps", true,
                      ulsp::test::tracked(files_in("src/deps", max_copied_files + 1))),
              Verdict::take)
        << "how much of it there is says nothing about an application's own code";
    EXPECT_TRUE(config.below_a_copy("lib/vendor/x/a.go"));
    EXPECT_FALSE(config.below_a_copy("lib/deps/vendor.go"));
}

TEST(EngineConfig, DepsBesideMixExsIsWhatMixFetched) {
    const Config config;
    const auto tracked =
        ulsp::test::tracked({"web/mix.exs", "web/deps/plug/lib/plug.ex", "api/deps/db.ex",
                             "web/lib/deps/own.ex", "web/xdeps/a.ex"});
    EXPECT_EQ(verdict(config, "web/deps", true, tracked), Verdict::left_out);
    EXPECT_EQ(verdict(config, "web/lib/deps", true, tracked), Verdict::take);
    EXPECT_EQ(verdict(config, "api/deps", true, tracked), Verdict::take);
}

TEST(EngineConfig, ASubmoduleInADirectoryNamedLikeADependencyIsOne) {
    const Config config;
    const auto tracked = ulsp::test::tracked({"extern/CMakeLists.txt", "src/a.c"},
                                             {"extern/json", "deps/zlib", "libs/ours"});
    EXPECT_EQ(verdict(config, "extern", true, tracked), Verdict::take);
    EXPECT_EQ(verdict(config, "extern/json", true, tracked), Verdict::left_out);
    EXPECT_EQ(verdict(config, "deps", true, tracked), Verdict::left_out) << "it holds no file";
    EXPECT_EQ(verdict(config, "libs/ours", true, tracked), Verdict::take);
}

TEST(EngineConfig, GitsIgnoreRulesHideNoTrackedFile) {
    const Config config;
    const IgnoreLayer git{nullptr, IgnoreRules::parse("lib/\n*.gen.ts\nPods/\nbuild/\n", "")};
    const auto tracked = ulsp::test::tracked({"lib/a.py", "src/x.gen.ts", "build/tool.py"});
    EXPECT_EQ(config.verdict(&git, tracked, "lib", true), Verdict::take_tracked);
    EXPECT_EQ(config.verdict(&git, tracked, "build", true), Verdict::take_tracked);
    EXPECT_EQ(config.verdict(&git, tracked, "src/x.gen.ts", false), Verdict::take);
    EXPECT_EQ(config.verdict(&git, tracked, "src/y.gen.ts", false), Verdict::ignored);
    EXPECT_EQ(config.verdict(&git, tracked, "web/lib", true), Verdict::ignored);
    EXPECT_EQ(config.verdict(&git, tracked, "Pods", true), Verdict::ignored)
        << "git ignores it and tracks nothing in it: nothing to report";
    EXPECT_EQ(config.verdict(&git, ulsp::test::tracked({"Pods/x.swift"}), "Pods", true),
              Verdict::left_out);
}

const std::string_view attributes = "# comment\n"
                                    "libs/** linguist-vendored\n"
                                    "*.pb.go linguist-generated=true\n"
                                    "api/gen.ts -diff linguist-generated\n"
                                    "libs/ours/** -linguist-vendored\n"
                                    "docs/** linguist-documentation\n"
                                    "*.sh text eol=lf\n";

TEST(EngineConfig, WhatGitattributesDeclaresIsLeftOut) {
    const Config config = Config::parse("", "ulsp.toml", "", attributes);
    EXPECT_EQ(verdict(config, "libs/x/a.c", false), Verdict::left_out);
    EXPECT_EQ(verdict(config, "pkg/api.pb.go", false, ulsp::test::tracked({"pkg/api.pb.go"})),
              Verdict::left_out);
    EXPECT_EQ(verdict(config, "api/gen.ts", false), Verdict::left_out);
    EXPECT_EQ(verdict(config, "libs/ours/a.c", false), Verdict::take) << "unset re-includes";
    EXPECT_EQ(verdict(config, "docs/a.md", false), Verdict::take);
    EXPECT_EQ(verdict(config, "run.sh", false), Verdict::take);
}

TEST(EngineConfig, ConfigReincludesVendoredCode) {
    const Config config = Config::parse("[index]\nexclude = [\"!third_party/\", \"!libs/**\"]\n",
                                        "ulsp.toml", "", "libs/** linguist-vendored\n");
    EXPECT_EQ(verdict(config, "third_party", true), Verdict::take);
    EXPECT_EQ(verdict(config, "libs/x/a.c", false), Verdict::take);
}

// Rails writes `vendor/* linguist-vendored`: the line that brings `vendor/` back brings
// its files back too, and nothing that is left out for another reason.
TEST(EngineConfig, TheEntryThatBringsOneBackIsExact) {
    struct Case {
        const char* path;
        bool is_dir;
        const char* attribute;
        const char* bring_back;
    };

    const std::string_view rails = "vendor/* linguist-vendored\n*.pb.go linguist-generated\n"
                                   "libs/** linguist-vendored\n";
    for (const Case& c :
         {Case{"vendor", true, "", "!/vendor/"},
          Case{"web/app/[slug]/node_modules", true, "", "!/web/app/\\[slug]/node_modules/"},
          Case{"a/api.pb.go", false, "*.pb.go", "!*.pb.go"},
          Case{"libs/x", true, "libs/**", "!libs/"}}) {
        const LeftOutRule rule = Config({}, rails).left_out_rule(c.path, c.is_dir);
        EXPECT_EQ(rule.attribute, c.attribute) << c.path;
        EXPECT_EQ(rule.bring_back, c.bring_back) << c.path;
        const std::string line = toml_line({.path = c.path, .bring_back = rule.bring_back});
        const Config back = Config::parse("[index]\n" + line + "\n", "ulsp.toml", "", rails);
        EXPECT_EQ(verdict(back, c.path, c.is_dir), Verdict::take) << line;
        if (c.is_dir) {
            const std::string dir(c.path);
            EXPECT_EQ(verdict(back, dir + "/a.js", false), Verdict::take) << line;
            EXPECT_EQ(verdict(back, dir + "/node_modules", true), Verdict::left_out) << line;
            EXPECT_EQ(verdict(back, "other/" + dir.substr(dir.rfind('/') + 1), true),
                      dir == "libs/x" ? Verdict::take : Verdict::left_out)
                << line << ": this directory, not every one of its name";
        }
    }
}

TEST(EngineConfig, LeftOutByNameBelowTheGitRootIsSpelledFromTheWorkspace) {
    const Config config("apps/web/", "");
    EXPECT_EQ(verdict(config, "apps/web/vendor", true), Verdict::left_out);
    EXPECT_EQ(config.left_out_rule("apps/web/vendor", true).bring_back, "!/vendor/");
    const Config back = Config::parse("[index]\nexclude = [\"!/vendor/\"]\n", "t", "apps/web/");
    EXPECT_EQ(verdict(back, "apps/web/vendor", true), Verdict::take);
}

TEST(EngineConfig, LoadReadsGitattributes) {
    const ulsp::test::TempDir dir;
    dir.write(".gitattributes", "blob/** linguist-vendored\n");
    const Config config = Config::load(dir.path(), "");
    EXPECT_EQ(verdict(config, "blob/a.js", false), Verdict::left_out);
}

TEST(EngineConfig, FullSchema) {
    const Config config = Config::parse(R"(
[index]
include = ["src/", "tools/*.py"]
exclude = ["**/fixtures/", "!build/"]
extensions = [".c", ".py"]

[languages]
"*.h" = "cpp"
"src/legacy/*.h" = "c"

[watch]
quiet = "50ms"
max_wait = "2s"
)",
                                        "ulsp.toml", "");
    EXPECT_EQ(verdict(config, "src/fixtures", true), Verdict::ignored);
    EXPECT_EQ(verdict(config, "build", true), Verdict::take) << "'!' re-includes a default";
    EXPECT_EQ(verdict(config, "node_modules", true), Verdict::left_out);
    EXPECT_TRUE(config.wants_file("src/a/b.c"));
    EXPECT_TRUE(config.wants_file("tools/x.py"));
    EXPECT_FALSE(config.wants_file("tools/deep/x.py"));
    EXPECT_FALSE(config.wants_file("src/a.rs")) << "extension filter";
    EXPECT_FALSE(config.wants_file("docs/a.c")) << "include filter";
    EXPECT_EQ(config.language("include/a.h"), "cpp");
    EXPECT_EQ(config.language("src/legacy/a.h"), "c") << "last matching override wins";
    EXPECT_EQ(config.language("a.c"), "");
    EXPECT_EQ(config.debounce().quiet.count(), 50);
    EXPECT_EQ(config.debounce().max_wait.count(), 2000);
}

TEST(EngineConfig, PatternsAnchorAtTheWorkspaceRootInsideALargerRepo) {
    const Config config = Config::parse("[index]\nexclude = [\"/gen/\"]\n", "t", "pkg/");
    EXPECT_EQ(verdict(config, "pkg/gen", true), Verdict::ignored);
    EXPECT_EQ(verdict(config, "gen", true), Verdict::take);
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
    EXPECT_NE(error_of("[watch]\nquiet = \"500ms\"\nmax_wait = \"100ms\"\n")
                  .find("ulsp.toml:3: watch.max_wait (100ms) is below watch.quiet (500ms)"),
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

TEST(EngineConfig, ATimeIsWrittenWithItsUnit) {
    EXPECT_NE(error_of("[watch]\nquiet = 2500\n").find("ulsp.toml:2: watch.quiet is 2500"),
              std::string::npos);
    EXPECT_NE(error_of("[watch]\nquiet = 2500\n").find("\"2500ms\""), std::string::npos);
    EXPECT_NE(error_of("[watch]\nquiet = \"2500\"\n").find("2500ms"), std::string::npos);
    EXPECT_NE(error_of("[watch]\nquiet = \"0\"\n").find("watch.quiet"), std::string::npos);
    EXPECT_NE(error_of("[watch]\nmax_wait = \"2m\"\n").find("watch.max_wait"), std::string::npos);
}

TEST(EngineConfig, TheKeysOf0xNameTheirReplacementAndItsValue) {
    const std::string quiet = error_of("[watch]\nquiet_ms = 2500\n");
    EXPECT_NE(quiet.find("ulsp.toml:2: key 'watch.quiet_ms'"), std::string::npos) << quiet;
    EXPECT_NE(quiet.find("write quiet = \"2500ms\""), std::string::npos) << quiet;
    const std::string wait = error_of("[watch]\nmax_wait_ms = 10000\n");
    EXPECT_NE(wait.find("write max_wait = \"10000ms\""), std::string::npos) << wait;
}

TEST(EngineConfig, AKeyOf0xThatDidNothingIsToBeDeleted) {
    for (const std::string value : {"[\"src/gen/\"]", "[]", "true"}) {
        const std::string error = error_of("[index]\nexclude = []\ndeprioritize = " + value + "\n");
        EXPECT_NE(error.find("ulsp.toml:3: key 'index.deprioritize' is not read any more"),
                  std::string::npos)
            << error;
        EXPECT_NE(error.find("it had no effect: delete the line"), std::string::npos) << error;
        EXPECT_NE(error.find("index.rank_lower"), std::string::npos)
            << "what does what its name said\n"
            << error;
    }
    EXPECT_NE(error_of("[watch]\ndeprioritize = []\n").find("unknown key 'watch.deprioritize'"),
              std::string::npos)
        << "it was a key of [index] alone";
}

TEST(EngineConfig, RankLowerNamesFilesAndDirectoriesOfTheWorkspace) {
    const auto config = Config::parse("[index]\nrank_lower = [\"legacy/\", \"*_client.ts\"]\n",
                                      "ulsp.toml", "services/shop/");
    EXPECT_TRUE(config.ranks_any_lower());
    EXPECT_TRUE(config.ranks_lower("legacy/a/b.py"))
        << "relative to the workspace, not to git's root";
    EXPECT_TRUE(config.ranks_lower("src/api_client.ts"));
    EXPECT_FALSE(config.ranks_lower("src/legacy.py"));
    EXPECT_FALSE(Config("").ranks_any_lower());
    for (const std::string entry : {"!legacy/", "# legacy", ""}) {
        EXPECT_NE(error_of("[index]\nrank_lower = [\"" + entry + "\"]\n")
                      .find("ulsp.toml:2: index.rank_lower entry '" + entry +
                            "' is not a positive pattern"),
                  std::string::npos)
            << entry;
    }
}

TEST(EngineConfig, LoadsUlspTomlOrLocalConfigButNotBoth) {
    const ulsp::test::TempDir dir;
    EXPECT_EQ(Config::load(dir.path(), "").debounce().quiet.count(), 2500) << "no file: defaults";

    dir.write("ulsp.toml", "[watch]\nquiet = \"10ms\"\n");
    EXPECT_EQ(Config::load(dir.path(), "").debounce().quiet.count(), 10);

    std::filesystem::create_directories(dir.path() / ".ulsp");
    dir.write(".ulsp/config.toml", "[watch]\nquiet = \"20ms\"\n");
    EXPECT_THROW(static_cast<void>(Config::load(dir.path(), "")), ConfigError);

    std::filesystem::remove(dir.path() / "ulsp.toml");
    EXPECT_EQ(Config::load(dir.path(), "").debounce().quiet.count(), 20);
}

TEST(EngineConfig, AFileThatOnlyCapsTheWaitKeepsWorking) {
    const Config config = Config::parse("[watch]\nmax_wait = \"1s\"\n", "ulsp.toml", "");
    EXPECT_EQ(config.debounce().max_wait.count(), 1000);
    EXPECT_EQ(config.debounce().quiet.count(), 1000) << "the default gives way to the cap";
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

// `ulsp.toml -> ~/.token`: the message about the first line would quote it.
TEST(EngineConfig, AConfigReachedThroughALinkIsRefusedWithoutReadingIt) {
    const ulsp::test::TempDir dir;
    const ulsp::test::TempDir outside;
    outside.write("config.toml", "SECRET\n");
    const auto expect_refused = [&] {
        try {
            static_cast<void>(Config::load(dir.path(), ""));
            FAIL() << "the link was followed";
        } catch (const ulsp::core::ConfigError& e) {
            EXPECT_EQ(std::string(e.what()).find("SECRET"), std::string::npos) << e.what();
            EXPECT_NE(e.problem().find("through a link"), std::string::npos) << e.problem();
        }
    };
    std::filesystem::create_symlink(outside.path() / "config.toml", dir.path() / "ulsp.toml");
    expect_refused();
    std::filesystem::remove(dir.path() / "ulsp.toml");
    std::filesystem::create_directory_symlink(outside.path(), dir.path() / ".ulsp");
    expect_refused();
}

TEST(EngineConfig, AnOversizedConfigIsRefusedBeforeItIsRead) {
    const ulsp::test::TempDir dir;
    std::filesystem::resize_file(dir.write("ulsp.toml", "[index]\n"),
                                 ulsp::workspace::max_index_bytes + 1);
    EXPECT_THROW(static_cast<void>(Config::load(dir.path(), "")), ulsp::core::IoError);
}

TEST(EngineConfig, OutsideNamesTheTestsThatStartTheProgram) {
    EXPECT_FALSE(Config::parse("", "ulsp.toml", "").outside()) << "nobody said";
    EXPECT_TRUE(Config::parse("[affected]\noutside = []\n", "ulsp.toml", "").outside()->empty());
    const Config config = Config::parse("[affected]\noutside = [\"tests/e2e/\", \"*_api.py\"]\n",
                                        "ulsp.toml", "sub/");
    ASSERT_EQ(config.outside()->size(), 2U);
    const auto& first = config.outside()->front();
    EXPECT_TRUE(first.pattern.covers("tests/e2e/test_web.py")) << "relative to the workspace";
    EXPECT_FALSE(first.pattern.covers("tests/test_web.py"));
    EXPECT_EQ(first.where, "ulsp.toml:2");
    for (const std::string_view entry : {"!tests/", "#x", ""}) {
        EXPECT_NE(error_of("[affected]\noutside = [\"" + std::string(entry) + "\"]\n")
                      .find("is not a positive pattern"),
                  std::string::npos)
            << entry;
    }
    EXPECT_NE(error_of("[affected]\noutsid = []\n").find("known keys in [affected]: outside"),
              std::string::npos);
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
