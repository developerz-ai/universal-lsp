// `ulsp.toml` is edited while its workspace is open, and nobody says so: what it asks for
// holds from the next `settle` or batch on, and a broken one takes nothing away.
#include "../core/temp_dir.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace ulsp::workspace;

using Paths = std::vector<std::string>;

class EngineWorkspaceConfig : public testing::Test {
protected:
    EngineWorkspaceConfig() {
        // Wall time far past any test file's mtime, so entries are not racy.
        clock_.advance(std::chrono::hours(24 * 365 * 100));
        file("src/a.h", "int a;");
        file("gen/b.c", "int b;");
    }

    void file(const std::string& rel, const std::string& text) const {
        fs::create_directories((dir_.path() / rel).parent_path());
        dir_.write(rel, text);
    }

    Workspace open(FileTable seed = {}, const std::string& below = "") {
        return Workspace(dir_.path() / below, pool_, clock_, ulsp::test::fake_watcher(kernel_),
                         GitEnv{dir_.path() / "no-home", {}}, std::move(seed));
    }

    static std::string language(const Workspace& ws, const std::string& path) {
        return std::string(ws.files().language(ws.files().find(path).value()));
    }

    ulsp::test::TempDir dir_;
    ulsp::core::BackgroundPool pool_{2};
    ulsp::core::FakeClock clock_;
    ulsp::test::FakeKernel kernel_;
};

TEST_F(EngineWorkspaceConfig, WhatIsExcludedGoesAndComesBackWithTheEntry) {
    Workspace ws = open();
    file("ulsp.toml", "[index]\nexclude = [\"gen/\"]\n");
    EXPECT_EQ(ws.settle().changed, (Paths{"gen/b.c", "ulsp.toml"}));
    EXPECT_FALSE(ws.files().find("gen/b.c"));
    fs::remove(dir_.path() / "ulsp.toml");
    EXPECT_EQ(ws.settle().changed, (Paths{"gen/b.c", "ulsp.toml"}));
    EXPECT_TRUE(ws.files().find("gen/b.c"));
}

TEST_F(EngineWorkspaceConfig, TheLocalFileAndGitattributesAreFollowedToo) {
    Workspace ws = open();
    file(".ulsp/config.toml", "[index]\nextensions = [\".h\"]\n"); // in no watched directory
    EXPECT_EQ(ws.settle().changed, (Paths{"gen/b.c"}));
    fs::remove_all(dir_.path() / ".ulsp");
    file(".gitattributes", "gen/** linguist-generated\n");
    ws.settle();
    EXPECT_FALSE(ws.files().find("gen/b.c"));
    EXPECT_TRUE(ws.files().find("src/a.h"));
}

// git reads neither file through a link, and neither where a directory has the name. The one over
// the workspace's root was read by itself, and led out of the repository.
TEST_F(EngineWorkspaceConfig, WhatGitReadsIsReadAsGitReadsIt) {
    fs::create_directories(dir_.path() / ".git");
    file("src/deep/c.h", "int c;");
    const ulsp::test::TempDir outside;
    outside.write("rules", "*.h\n");
    outside.write("attributes", "*.h linguist-generated\n");
    const auto has_all = [&] {
        EXPECT_TRUE(open({}, "src").files().find("a.h")) << "from below the top of the repository";
        EXPECT_TRUE(open({}, "src").files().find("deep/c.h"));
        EXPECT_TRUE(open().files().find("src/a.h"));
    };
    for (const std::string name : {".gitignore", ".gitattributes"}) {
        SCOPED_TRACE(name);
        fs::create_directories(dir_.path() / name);
        has_all();
        fs::remove(dir_.path() / name);
        std::error_code error;
        fs::create_symlink(outside.path() / (name == ".gitignore" ? "rules" : "attributes"),
                           dir_.path() / name, error);
#ifdef _WIN32
        if (error == std::errc::permission_denied || error.value() == 1314) {
            GTEST_SKIP() << "Creating a Windows symlink requires Developer Mode or elevation";
        }
#endif
        ASSERT_FALSE(error) << error.message();
        has_all();
        fs::remove(dir_.path() / name);
    }
    file(".gitignore", "*.h\n");
    EXPECT_FALSE(open({}, "src").files().find("a.h")) << "a file of that name is read";
}

// The same bytes in another language are another file to the index.
TEST_F(EngineWorkspaceConfig, AFileWhoseLanguageIsSetHasChanged) {
    file("ulsp.toml", "[languages]\n\"*.h\" = \"c\"\n");
    Workspace ws = open();
    EXPECT_EQ(language(ws, "src/a.h"), "c");
    file("ulsp.toml", "[languages]\n\"*.h\" = \"cpp\"\n");
    EXPECT_EQ(ws.settle().changed, (Paths{"src/a.h", "ulsp.toml"}));
    EXPECT_EQ(language(ws, "src/a.h"), "cpp");
    fs::remove(dir_.path() / "ulsp.toml");
    EXPECT_EQ(ws.settle().changed, (Paths{"src/a.h", "ulsp.toml"}));
    EXPECT_EQ(language(ws, "src/a.h"), "");
    EXPECT_TRUE(ws.settle().changed.empty()) << "once";
}

// Edited while nobody had the workspace open: the table comes from the cache.
TEST_F(EngineWorkspaceConfig, AWarmStartHasTheLanguagesOfNow) {
    std::vector<StoredFile> stored = open().files().stored();
    file("ulsp.toml", "[languages]\n\"*.h\" = \"cpp\"\n");
    Workspace ws = open(FileTable::restore(std::move(stored)));
    EXPECT_EQ(ws.settle(Epoch(0)).changed, (Paths{"src/a.h", "ulsp.toml"}));
    EXPECT_EQ(language(ws, "src/a.h"), "cpp");
}

TEST_F(EngineWorkspaceConfig, WithNobodyAskingABatchBringsTheNewSettings) {
    Workspace ws = open();
    file("ulsp.toml", "[index]\nexclude = [\"gen/\"]\n[watch]\nquiet = \"10ms\"\n");
    kernel_.path("ulsp.toml");
    ws.pump(0ms);
    clock_.advance(DebounceConfig{}.quiet);
    ws.pump(0ms);
    EXPECT_FALSE(ws.files().find("gen/b.c"));

    file("src/c.c", "int c;");
    kernel_.path("src/c.c");
    ws.pump(0ms);
    clock_.advance(10ms); // the quiet period it asks for
    ws.pump(0ms);
    EXPECT_TRUE(ws.files().find("src/c.c"));
}

TEST_F(EngineWorkspaceConfig, ABrokenFileLeavesWhatHeldAndSaysWhy) {
    file("ulsp.toml", "[index]\nexclude = [\"gen/\"]\n");
    Workspace ws = open();
    file("ulsp.toml", "[index]\nexclud = []\n");
    file("src/new.c", "int n;");
    kernel_.path("src/new.c");
    kernel_.path("ulsp.toml");
    EXPECT_EQ(ws.settle().changed, (Paths{"src/new.c", "ulsp.toml"}));
    EXPECT_FALSE(ws.files().find("gen/b.c")) << "still excluded";
    ASSERT_TRUE(ws.status().config_refused);
    EXPECT_NE(ws.status().config_refused->problem.find("exclud"), std::string::npos)
        << ws.status().config_refused->problem;
    EXPECT_FALSE(ws.status().config_refused->fix.empty());

    file("ulsp.toml", "[index]\nexclude = []\n");
    ws.settle();
    EXPECT_FALSE(ws.status().config_refused);
    EXPECT_TRUE(ws.files().find("gen/b.c"));
}

} // namespace
