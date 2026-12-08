// The update module's local pieces: install-manager detection, atomic replace
// and rollback, and the update-notice policy. No network.
#include "engine/update/install_location.hpp"
#include "engine/update/notice.hpp"
#include "engine/update/replace.hpp"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using ulsp::update::detect_manager;
using ulsp::update::Manager;

TEST(EngineUpdateLocation, DetectsPackageManagersByPath) {
    EXPECT_EQ(detect_manager("/home/u/.local/bin/ulsp"), Manager::none);
    EXPECT_EQ(detect_manager("/usr/local/bin/ulsp"), Manager::none);
    EXPECT_EQ(detect_manager("/usr/bin/ulsp"), Manager::system_package);
    EXPECT_EQ(detect_manager("/opt/homebrew/Cellar/ulsp/0.1.0/bin/ulsp"), Manager::homebrew);
    EXPECT_EQ(detect_manager("/home/linuxbrew/.linuxbrew/Cellar/ulsp/0.1.0/bin/ulsp"),
              Manager::homebrew);
    EXPECT_EQ(detect_manager("/home/u/.npm/_npx/1/node_modules/@developerz-ai/ulsp-linux-x64/"
                             "bin/ulsp"),
              Manager::npm);
    EXPECT_EQ(detect_manager("C:\\Users\\u\\scoop\\apps\\ulsp\\current\\bin\\ulsp.exe"),
              Manager::scoop);
    EXPECT_EQ(detect_manager("C:\\Users\\u\\AppData\\Local\\Microsoft\\WinGet\\Packages\\"
                             "DeveloperzAI.ulsp\\bin\\ulsp.exe"),
              Manager::winget);
    EXPECT_NE(ulsp::update::manager_update_command(Manager::homebrew).find("brew"),
              std::string_view::npos);
}

TEST(EngineUpdateLocation, KnowsItsOwnTargetAndExecutable) {
    const auto self = ulsp::update::current_executable();
    ASSERT_TRUE(self);
    EXPECT_TRUE(fs::is_regular_file(self.value()));
    EXPECT_TRUE(ulsp::update::executable_name().starts_with("bin/ulsp"));
    EXPECT_FALSE(ulsp::update::release_target().empty());
}

class TempDir {
public:
    TempDir()
        : path_(fs::temp_directory_path() /
                ("ulsp-update-" +
                 std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
                 ::testing::UnitTest::GetInstance()->current_test_info()->name())) {
        fs::remove_all(path_);
        fs::create_directories(path_);
    }

    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

void spit(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    out << bytes;
}

TEST(EngineUpdateReplace, ReplacesAtomicallyAndKeepsThePrevious) {
    const TempDir dir;
    const fs::path target = dir.path() / "ulsp";
    spit(target, "old");
    ASSERT_TRUE(ulsp::update::replace_binary(target, "new"));
    EXPECT_EQ(slurp(target), "new");
    EXPECT_EQ(slurp(ulsp::update::previous_path(target)), "old");
#if !defined(_WIN32)
    EXPECT_EQ(fs::status(target).permissions() & fs::perms::all,
              fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec |
                  fs::perms::others_read | fs::perms::others_exec);
#endif
    // Nothing else is left beside it.
    EXPECT_EQ(std::distance(fs::directory_iterator(dir.path()), fs::directory_iterator{}), 2);
}

TEST(EngineUpdateReplace, RollbackSwapsAndASecondRollbackUndoesIt) {
    const TempDir dir;
    const fs::path target = dir.path() / "ulsp";
    spit(target, "v1");
    ASSERT_TRUE(ulsp::update::replace_binary(target, "v2"));
    ASSERT_TRUE(ulsp::update::rollback_binary(target));
    EXPECT_EQ(slurp(target), "v1");
    EXPECT_EQ(slurp(ulsp::update::previous_path(target)), "v2");
    ASSERT_TRUE(ulsp::update::rollback_binary(target));
    EXPECT_EQ(slurp(target), "v2");
}

TEST(EngineUpdateReplace, RollbackWithoutAPreviousIsAnError) {
    const TempDir dir;
    const fs::path target = dir.path() / "ulsp";
    spit(target, "only");
    const auto result = ulsp::update::rollback_binary(target);
    ASSERT_FALSE(result);
    EXPECT_EQ(slurp(target), "only");
}

TEST(EngineUpdateReplace, AnUnwritableDirectoryLeavesTheTargetAlone) {
    const auto result = ulsp::update::replace_binary("/nonexistent-dir/ulsp", "new");
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code(), ulsp::core::ErrorCode::io);
}

ulsp::update::NoticeInputs due_inputs(std::span<const std::string_view> args) {
    ulsp::update::NoticeInputs inputs;
    inputs.args = args;
    inputs.stderr_is_terminal = true;
    inputs.state.notice = true;
    inputs.now = std::chrono::system_clock::time_point{1000h};
    return inputs;
}

TEST(EngineUpdateNotice, DueOnlyWhenEveryConditionHolds) {
    const std::array<std::string_view, 1> version{"--version"};
    EXPECT_TRUE(ulsp::update::notice_due(due_inputs(version)));

    auto off = due_inputs(version);
    off.state.notice = false; // the default
    EXPECT_FALSE(ulsp::update::notice_due(off));

    auto piped = due_inputs(version);
    piped.stderr_is_terminal = false;
    EXPECT_FALSE(ulsp::update::notice_due(piped));

    auto ci = due_inputs(version);
    ci.environment_opted_out = true;
    EXPECT_FALSE(ulsp::update::notice_due(ci));
}

TEST(EngineUpdateNotice, NeverForServeInAnyMode) {
    for (const auto& args : {std::array<std::string_view, 3>{"serve", "--mcp", "--no-daemon"},
                             std::array<std::string_view, 3>{"serve", "--lsp", ""}}) {
        EXPECT_FALSE(ulsp::update::notice_due(due_inputs(args)));
    }
    EXPECT_FALSE(ulsp::update::notice_due(due_inputs({})));
}

TEST(EngineUpdateNotice, AtMostOncePerDay) {
    const std::array<std::string_view, 1> help{"help"};
    auto inputs = due_inputs(help);
    inputs.state.last_check = inputs.now - 23h;
    EXPECT_FALSE(ulsp::update::notice_due(inputs));
    inputs.state.last_check = inputs.now - 24h;
    EXPECT_TRUE(ulsp::update::notice_due(inputs));
    inputs.state.last_check = inputs.now + 1h; // clock moved back a little
    EXPECT_FALSE(ulsp::update::notice_due(inputs));
}

TEST(EngineUpdateNotice, StateRoundTripsAndDefaultsWhenAbsent) {
    const TempDir dir;
    const auto empty = ulsp::update::load_state(dir.path());
    ASSERT_TRUE(empty);
    EXPECT_FALSE(empty.value().notice);
    EXPECT_FALSE(empty.value().last_check);
    const ulsp::update::UpdateState state{true, std::chrono::system_clock::time_point{42s}};
    ASSERT_TRUE(ulsp::update::save_state(dir.path() / "nested", state));
    const auto loaded = ulsp::update::load_state(dir.path() / "nested");
    ASSERT_TRUE(loaded);
    EXPECT_TRUE(loaded.value().notice);
    EXPECT_EQ(loaded.value().last_check, state.last_check);
    spit(dir.path() / "update.json", "[corrupt");
    EXPECT_FALSE(ulsp::update::load_state(dir.path()));
}

} // namespace
