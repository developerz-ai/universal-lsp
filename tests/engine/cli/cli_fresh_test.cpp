// A question asked right after a write is about the code as it is: the command takes in what
// changed since the last sync, for its answer alone. What it cannot take in, its status says;
// and the lines it offers next are commands a shell runs.
#include "cli/shell_commands.hpp"
#include "cli_fixture.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/shell_word.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class CliFreshTest : public CliFixture {
protected:
    CliFreshTest() {
        age(repo());
        EXPECT_EQ(run({"init"}).exit, cli::Exit::ok);
    }

    /// More files than a question takes in at once, each with a function of its own.
    void write_many() const {
        for (int i = 0; i < 300; ++i) {
            const std::string n = std::to_string(i);
            spit(repo() / ("burst/b" + n + ".ts"),
                 "export function burstFn" + n + "(): number {\n  return " + n + ";\n}\n");
        }
    }

    static std::vector<std::string> next_lines(const std::string& text) {
        std::vector<std::string> out;
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);) {
            if (line.starts_with("next: ")) {
                out.push_back(line.substr(6));
            }
        }
        return out;
    }

    std::string stored_index() const { return slurp(cache_dir() / cache::index_file); }
};

TEST_F(CliFreshTest, EveryQuestionSeesAFunctionJustWritten) {
    const auto before = stored_index();
    spit(repo() / "src/fresh.ts",
         "import { parseConfig } from './config';\nexport function justWritten(): void {\n"
         "  parseConfig('x');\n}\n");
    const auto explored = run({"explore", "justWritten"});
    EXPECT_EQ(explored.exit, cli::Exit::ok);
    EXPECT_TRUE(explored.out.starts_with("status: ok\n")) << explored.out;
    EXPECT_NE(explored.out.find("pending 0 files"), std::string::npos) << explored.out;
    EXPECT_NE(explored.out.find("export function justWritten(): void {"), std::string::npos)
        << explored.out;
    EXPECT_NE(run({"search", "justWritten"}).out.find("src/fresh.ts:2"), std::string::npos);
    EXPECT_EQ(run({"symbol", "justWritten"}).exit, cli::Exit::ok);
    const auto callers = run({"relations", "parseConfig"});
    EXPECT_NE(callers.out.find("justWritten"), std::string::npos) << callers.out;
    EXPECT_EQ(run({"path", "justWritten", "parseConfig"}).exit, cli::Exit::ok);
    EXPECT_NE(run({"impact", "parseConfig"}).out.find("justWritten"), std::string::npos);
    for (const auto* told : {"changed on disk", "ulsp sync"}) {
        EXPECT_EQ((explored.out + callers.out).find(told), std::string::npos) << told;
    }

    fs::remove(repo() / "src/fresh.ts");
    EXPECT_EQ(run({"symbol", "justWritten"}).exit, cli::Exit::verdict_false);
    EXPECT_EQ(stored_index(), before) << "a question wrote to the index";
}

TEST_F(CliFreshTest, NoQuestionSeesAFunctionWhoseFileIsGone) {
    const auto before = stored_index();
    ASSERT_EQ(run({"symbol", "parseConfig"}).exit, cli::Exit::ok);
    fs::remove(repo() / "src/config.ts");
    EXPECT_EQ(run({"symbol", "parseConfig"}).exit, cli::Exit::verdict_false);
    const auto found = run({"search", "parseConfig"});
    EXPECT_EQ(found.out.find("src/config.ts"), std::string::npos) << found.out;
    EXPECT_EQ(stored_index(), before) << "a question wrote to the index";
}

TEST_F(CliFreshTest, StatusIsAboutTheIndexAsItWasSaved) {
    spit(repo() / "src/fresh.ts", "export function justWritten(): void {}\n");
    ASSERT_EQ(run({"explore", "justWritten"}).exit, cli::Exit::ok);
    const auto status = run({"status", "--strict"});
    EXPECT_EQ(status.exit, cli::Exit::verdict_false);
    EXPECT_NE(status.out.find("1 pending"), std::string::npos) << status.out;
    EXPECT_EQ(run({"sync"}).out, "changed 1 files\n");
    EXPECT_EQ(run({"status", "--strict"}).exit, cli::Exit::ok);
}

TEST_F(CliFreshTest, SyncFindsAnEqualSizeAndOldWriteTimeReplacement) {
    const auto file = repo() / "src/replaced.ts";
    spit(file, "export function beforeReplacement(): void {}\n");
    age(repo());
    const auto indexed = run({"sync"});
    ASSERT_EQ(indexed.exit, cli::Exit::ok) << indexed.err;
    ASSERT_EQ(indexed.out, "changed 1 files\n");
    const auto warm_before = run({"sync"});
    ASSERT_EQ(warm_before.exit, cli::Exit::ok) << warm_before.err;
    ASSERT_EQ(warm_before.out, "changed 0 files\n");
    const auto before = stored_index();
    ASSERT_FALSE(before.empty());
    const auto written = fs::last_write_time(file);
    const auto size = fs::file_size(file);

    // Each run reloads the persisted index, with no daemon or watcher to catch the move.
    const auto replacement = scratch_.path() / "replacement.ts";
    spit(replacement, "export function newestReplacement(): void {}\n");
    fs::last_write_time(replacement, written);
    ASSERT_EQ(fs::file_size(replacement), size);
    ASSERT_EQ(fs::last_write_time(replacement), written);
    const auto moved = core::move_file(replacement, file);
    ASSERT_FALSE(moved) << moved.message();
    ASSERT_EQ(fs::file_size(file), size);
    ASSERT_EQ(fs::last_write_time(file), written);

    const auto synced = run({"sync"});
    ASSERT_EQ(synced.exit, cli::Exit::ok) << synced.err;
    EXPECT_EQ(synced.out, "changed 1 files\n");
    ASSERT_NE(stored_index(), before);
    // Inspect the saved symbols before a question can see them via its freshness overlay.
    {
        const auto saved = cache::load_checkpoint(cache_dir(), {});
        ASSERT_NE(saved.state.model, nullptr);
        const auto& symbols = saved.state.model->table;
        bool saved_replacement = false;
        for (analysis::index::Row row = 0; row < symbols.size(); ++row) {
            if (!symbols.live(row)) {
                continue;
            }
            const auto name = symbols.name(row);
            EXPECT_NE(name, "beforeReplacement");
            if (name == "newestReplacement") {
                EXPECT_EQ(symbols.path(row), "src/replaced.ts");
                saved_replacement = true;
            }
        }
        EXPECT_TRUE(saved_replacement);
    }
    const auto found = run({"symbol", "newestReplacement"});
    EXPECT_EQ(found.exit, cli::Exit::ok) << found.err;
    EXPECT_NE(found.out.find("newestReplacement"), std::string::npos) << found.out;
    EXPECT_NE(found.out.find("src/replaced.ts"), std::string::npos) << found.out;
    EXPECT_EQ(run({"symbol", "beforeReplacement"}).exit, cli::Exit::verdict_false);

    const auto warm = run({"sync"});
    EXPECT_EQ(warm.exit, cli::Exit::ok) << warm.err;
    EXPECT_EQ(warm.out, "changed 0 files\n");
}

TEST_F(CliFreshTest, OfABurstItTakesInWhatItIsAskedAbout) {
    write_many();
    const auto r = run({"explore", "burstFn217"});
    EXPECT_EQ(r.exit, cli::Exit::ok);
    EXPECT_TRUE(r.out.starts_with("status: ok\n")) << r.out;
    EXPECT_NE(r.out.find("return 217;"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("pending 0 files"), std::string::npos) << r.out;
}

TEST_F(CliFreshTest, OfABurstATraceTakesInTheFilesOfItsFrames) {
    write_many();
    // Of this checkout, of another one, and by their names alone.
    const std::string here = (repo() / "burst/b217.ts").string();
    for (const auto& path : {here, std::string("/app/burst/b217.ts"), std::string("b217.ts")}) {
        const auto r = run({"trace"}, "Error: x\n    at burstFn217 (" + path + ":2:3)\n");
        EXPECT_EQ(r.exit, cli::Exit::ok) << path;
        EXPECT_TRUE(r.out.starts_with("status: ok\n")) << r.out;
        EXPECT_NE(r.out.find("burstFn217"), std::string::npos) << r.out;
    }
#if !defined(_WIN32)
    const auto link = scratch_.path() / "link";
    fs::create_directory_symlink(repo(), link);
    const auto r = run({"trace"}, "    at f (" + (link / "src/gone.ts").string() + ":2:3)\n");
    EXPECT_TRUE(r.out.starts_with("status: partial\n")) << r.out;
#endif
}

TEST_F(CliFreshTest, WhatItDidNotTakeInMakesTheAnswerPartialNotOk) {
    write_many();
    // Close to names that are here, and called like none of them.
    for (const auto* asked : {"parseConfigs", "zqxGoneFn"}) {
        const auto r = run({"explore", asked});
        EXPECT_TRUE(r.out.starts_with("status: partial\n")) << r.out;
        EXPECT_NE(r.out.find("changed on disk since the index was made may have it"),
                  std::string::npos)
            << r.out;
        const auto next = next_lines(r.out);
        ASSERT_FALSE(next.empty()) << r.out;
        EXPECT_EQ(next.front(), "ulsp sync");
    }
    ASSERT_EQ(run({"sync"}).exit, cli::Exit::ok);
    const auto synced = run({"explore", "zqxGoneFn"});
    EXPECT_TRUE(synced.out.starts_with("status: not_found\n")) << synced.out;
    EXPECT_EQ(synced.exit, cli::Exit::verdict_false);
}

TEST_F(CliFreshTest, WhatComesNextIsACommandOfTheShell) {
    std::size_t offered = 0;
    const std::string root = repo().string();
    // For a POSIX shell (docs/engine/cli-json.md): quoted where a path has a `\`, as on Windows.
    const std::string named = " --root=" + core::shell_word(root);
    for (const auto& args : std::vector<std::vector<std::string_view>>{
             {"explore", "parseConfig"},
             {"explore", "how is the config parsed"},
             {"explore", "zqxGoneFn"},
             {"explore", "--root", root, "parseConfig"},
             {"map"},
             {"sg", "nothingLikeIt($X)", "--lang", "typescript"},
             {"trace"}}) {
        const auto r = run(args, "Error: x\n    at main (src/main.ts:5:3)\n");
        for (const auto& line : next_lines(r.out)) {
            ++offered;
            EXPECT_TRUE(line.starts_with("ulsp ")) << line;
            expect_runnable(line);
            if (std::ranges::count(args, "--root") != 0) {
                EXPECT_NE(line.find(named), std::string::npos) << line;
            }
        }
        if (r.out.starts_with("status: not_found")) { // everything is in it: no sync helps
            EXPECT_EQ(r.out.find("next: ulsp sync"), std::string::npos) << r.out;
        }
    }
    EXPECT_GE(offered, 7U);
}

TEST(CliShellCommands, ACallNoVerbStandsForIsABug) {
    EXPECT_EQ(cli::shell_command({"impact", {{"handles", R"(["#a1b2c3","it's"])"}}}, std::nullopt),
              R"(ulsp impact -- '#a1b2c3' 'it'\''s')");
    EXPECT_EQ(cli::shell_command({"settle", {}}, "/a b"), "ulsp sync --root='/a b'");
    EXPECT_THROW((void)cli::shell_command({"rename", {}}, std::nullopt), core::InvariantError);
    EXPECT_THROW((void)cli::shell_command({"search", {{"limit", "3"}}}, std::nullopt),
                 core::InvariantError);
}

} // namespace
} // namespace ulsp::test
