// The update module's local pieces: where a binary lives and who may replace it, atomic
// replace and rollback, and the update-notice policy. No network.
#include "../cli/next_commands.hpp"
#include "../core/temp_dir.hpp"
#include "engine/core/handles.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/notice.hpp"
#include "engine/update/replace.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h first: the security declarations need its types.
#include <sddl.h>
#else
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using ulsp::update::detect_manager;
using ulsp::update::Manager;
using ulsp::update::ReplaceAccess;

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

TEST(EngineUpdateLocation, DetectsPackageManagersByPath) {
    EXPECT_EQ(detect_manager("/home/u/.local/bin/ulsp"), Manager::none);
    EXPECT_EQ(detect_manager("/usr/local/bin/ulsp"), Manager::none);
    EXPECT_EQ(detect_manager("/usr/bin/ulsp"), Manager::system_package);
    EXPECT_EQ(detect_manager("/opt/homebrew/Cellar/ulsp/0.1.0/bin/ulsp"), Manager::homebrew);
    EXPECT_EQ(detect_manager("/home/linuxbrew/.linuxbrew/Cellar/ulsp/0.1.0/bin/ulsp"),
              Manager::homebrew);
    EXPECT_EQ(detect_manager("/home/u/.npm/_npx/1/node_modules/@developerz.ai/ulsp-linux-x64/"
                             "bin/ulsp"),
              Manager::npm);
    EXPECT_EQ(detect_manager("C:\\Users\\u\\scoop\\apps\\ulsp\\current\\bin\\ulsp.exe"),
              Manager::scoop);
    EXPECT_EQ(detect_manager("C:\\Users\\u\\AppData\\Local\\Microsoft\\WinGet\\Packages\\"
                             "DeveloperzAI.ulsp\\bin\\ulsp.exe"),
              Manager::winget);
}

// No apt, dnf or winget repository carries ulsp: the advice has to name the release's own files.
TEST(EngineUpdateLocation, TheAdviceNamesFilesThatExist) {
    const ulsp::update::Version release{1, 2, 3, {}};
    const auto advice = [&](Manager manager, std::string_view target) {
        return ulsp::update::manager_update_advice(manager, release, target);
    };
    const std::string page = "https://github.com/developerz-ai/universal-lsp/releases";
    EXPECT_EQ(advice(Manager::system_package, "linux-x64"),
              "curl -fLO " + page +
                  "/download/v1.2.3/ulsp_1.2.3_amd64.deb && "
                  "sudo apt install ./ulsp_1.2.3_amd64.deb (Debian, Ubuntu), or sudo dnf install " +
                  page + "/download/v1.2.3/ulsp-1.2.3-1.x86_64.rpm (Fedora, RHEL)");
    const std::string arm = advice(Manager::system_package, "linux-arm64");
    EXPECT_NE(arm.find("/ulsp_1.2.3_arm64.deb "), std::string::npos) << arm;
    EXPECT_NE(arm.find("/ulsp-1.2.3-1.aarch64.rpm "), std::string::npos) << arm;
    EXPECT_EQ(advice(Manager::winget, "windows-x64"),
              "winget upgrade --manifest <a directory with the three DeveloperzAI.ulsp*.yaml of " +
                  page + "/tag/v1.2.3>");
    EXPECT_EQ(advice(Manager::homebrew, "darwin-arm64"), "brew upgrade ulsp");
    EXPECT_EQ(advice(Manager::none, "linux-x64"), "ulsp update");
}

TEST(EngineUpdateLocation, AManagersCommandRunsAsItIs) {
    using ulsp::update::manager_update_command;
    const ulsp::update::Version release{1, 2, 3, {}};
    for (const auto manager : {Manager::none, Manager::npm, Manager::homebrew, Manager::scoop,
                               Manager::winget, Manager::system_package}) {
        const std::string command = manager_update_command(manager);
        const std::string advice = ulsp::update::manager_update_advice(manager, release);
        EXPECT_EQ(command.empty(), ulsp::update::updates_from_a_file(manager)) << command;
        if (!command.empty()) {
            ulsp::test::expect_runnable(command);
        }
        EXPECT_NE(advice, "");
        EXPECT_TRUE(advice.starts_with(command)) << advice;
    }
}

TEST(EngineUpdateLocation, KnowsTheDirectoryOfOneVersion) {
    using ulsp::update::version_directory;
    EXPECT_EQ(version_directory("/home/u/.local/share/mise/installs/ulsp/1.0.0/bin/ulsp"),
              fs::path("/home/u/.local/share/mise/installs/ulsp/1.0.0"));
    EXPECT_EQ(version_directory("/opt/ulsp/v1.1.0-beta.1/ulsp"),
              fs::path("/opt/ulsp/v1.1.0-beta.1"));
    for (const char* own : {"/home/u/.local/bin/ulsp", "/opt/python3.12/ulsp", "/srv/2.0/ulsp",
                            "/opt/1.0.0", "ulsp", ""}) {
        EXPECT_EQ(version_directory(own), fs::path()) << own;
    }
}

TEST(EngineUpdateLocation, KnowsWhatThisUserMayReplace) {
    using ulsp::update::replaceable;
    const ulsp::test::TempDir dir;
    const fs::path binary = dir.path() / "ulsp";
    EXPECT_EQ(replaceable(binary).access, ReplaceAccess::failed) << "there is none";
    spit(binary, "x");
    EXPECT_EQ(replaceable(binary).access, ReplaceAccess::allowed);
#if !defined(_WIN32)
    if (::geteuid() == 0) {
        return; // root may write all of it
    }
    fs::permissions(binary, fs::perms::owner_read | fs::perms::owner_exec);
    EXPECT_EQ(replaceable(binary).access, ReplaceAccess::denied) << "somebody made it read-only";
    fs::permissions(binary, fs::perms::owner_all);
    fs::permissions(dir.path(), fs::perms::owner_read | fs::perms::owner_exec);
    EXPECT_EQ(replaceable(binary).access, ReplaceAccess::denied) << "nothing can be put beside it";
    fs::permissions(dir.path(), fs::perms::owner_all);
#endif
    EXPECT_EQ(std::distance(fs::directory_iterator(dir.path()), {}), 1) << "asking leaves nothing";
}

#if defined(_WIN32)
class SavedDacl {
public:
    explicit SavedDacl(const fs::path& path) : path_(path) {}

    SavedDacl(const SavedDacl&) = delete;
    SavedDacl& operator=(const SavedDacl&) = delete;

    bool restrict_to(const wchar_t* sddl) {
        constexpr auto dacl = DACL_SECURITY_INFORMATION;
        DWORD size = 0;
        static_cast<void>(::GetFileSecurityW(path_.c_str(), dacl, nullptr, 0, &size));
        original_.resize(size);
        if (original_.empty() ||
            !::GetFileSecurityW(path_.c_str(), dacl, original_.data(), size, &size)) {
            return false;
        }
        SECURITY_DESCRIPTOR_CONTROL control = 0;
        DWORD revision = 0;
        if (!::GetSecurityDescriptorControl(original_.data(), &control, &revision)) {
            return false;
        }
        PSECURITY_DESCRIPTOR raw = nullptr;
        if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &raw,
                                                                    nullptr)) {
            return false;
        }
        const ulsp::core::WinLocal descriptor(raw);
        if (!::SetFileSecurityW(path_.c_str(), dacl | PROTECTED_DACL_SECURITY_INFORMATION,
                                descriptor.get())) {
            return false;
        }
        restore_flags_ =
            dacl | ((control & SE_DACL_PROTECTED) != 0 ? PROTECTED_DACL_SECURITY_INFORMATION
                                                       : UNPROTECTED_DACL_SECURITY_INFORMATION);
        return true;
    }

    ~SavedDacl() {
        if (restore_flags_ != 0) {
            EXPECT_NE(::SetFileSecurityW(path_.c_str(), restore_flags_, original_.data()), FALSE);
        }
    }

private:
    fs::path path_;
    std::vector<std::byte> original_;
    SECURITY_INFORMATION restore_flags_ = 0;
};

TEST(EngineUpdateLocation, DeleteDeniedDoesNotWaitOrReportSharingContention) {
    using namespace ulsp::update;
    const ulsp::test::TempDir dir;
    const auto parent = dir.path() / "bin";
    fs::create_directory(parent);
    const auto binary = parent / "ulsp.exe";
    spit(binary, "x");
    SavedDacl parent_dacl(parent);
    SavedDacl binary_dacl(binary);
    // Deny both ways to delete a file; keep all other rights for the test's owner.
    ASSERT_TRUE(parent_dacl.restrict_to(L"D:P(D;;0x40;;;WD)(A;;GA;;;OW)(A;;GR;;;WD)"));
    ASSERT_TRUE(binary_dacl.restrict_to(L"D:P(D;;SD;;;WD)(A;;GA;;;OW)(A;;GR;;;WD)"));
    int waits = 0;
    const auto probe = replaceable(binary, ProbeWait::bounded, [&] { ++waits; });
    EXPECT_EQ(probe.access, ReplaceAccess::denied);
    EXPECT_EQ(probe.error.value(), static_cast<int>(ERROR_ACCESS_DENIED));
    EXPECT_EQ(waits, 0);
}

TEST(EngineUpdateLocation, ParentDenialTakesPrecedenceOverSharingContention) {
    using namespace ulsp::update;
    const ulsp::test::TempDir dir;
    const auto binary = dir.path() / "ulsp.exe";
    spit(binary, "x");
    const auto reader =
        ulsp::core::own_handle(::CreateFileW(binary.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    ASSERT_NE(reader, nullptr);
    ASSERT_EQ(replaceable(binary).access, ReplaceAccess::busy);
    SavedDacl parent(dir.path());
    ASSERT_TRUE(parent.restrict_to(L"D:P(D;;0x2;;;WD)(A;;GA;;;OW)(A;;GR;;;WD)"));
    int waits = 0;
    const auto probe = replaceable(binary, ProbeWait::bounded, [&] { ++waits; });
    EXPECT_EQ(probe.access, ReplaceAccess::denied);
    EXPECT_EQ(probe.error, std::error_code(ERROR_ACCESS_DENIED, std::system_category()));
    EXPECT_EQ(waits, 0);
}
#endif

#if defined(__linux__)
TEST(EngineUpdateLocation, KnowsAContainerByItsMarks) {
    const ulsp::test::TempDir docker;
    spit(docker.path() / ".dockerenv", "");
    EXPECT_TRUE(ulsp::update::in_container("/proc/self/exe", docker.path()));
    const ulsp::test::TempDir podman;
    fs::create_directory(podman.path() / "run");
    spit(podman.path() / "run" / ".containerenv", "");
    EXPECT_TRUE(ulsp::update::in_container("/proc/self/exe", podman.path()));
    // /proc is on no overlay, wherever this runs.
    const ulsp::test::TempDir machine;
    EXPECT_FALSE(ulsp::update::in_container("/proc/self", machine.path()));
}
#endif

TEST(EngineUpdateLocation, KnowsItsOwnTargetAndExecutable) {
    const auto self = ulsp::update::current_executable();
    ASSERT_TRUE(self);
    EXPECT_TRUE(fs::is_regular_file(self.value()));
    EXPECT_TRUE(ulsp::update::executable_name().starts_with("bin/ulsp"));
    EXPECT_FALSE(ulsp::update::release_target().empty());
}

/// Takes any new binary: what is tested is where the files go.
ulsp::core::Result<std::monostate> any(const fs::path& staged) {
    EXPECT_TRUE(fs::is_regular_file(staged));
    return std::monostate{};
}

#if defined(_WIN32)
TEST(EngineUpdateReplace, ASharingViolationMovingTheTargetLeavesItIntact) {
    const ulsp::test::TempDir dir;
    const fs::path target = dir.path() / "ulsp.exe";
    spit(target, "old");
    const auto open =
        ulsp::core::own_handle(::CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    ASSERT_NE(open, nullptr);
    unsigned waits = 0;
    const auto probe =
        ulsp::update::replaceable(target, ulsp::update::ProbeWait::bounded, [&] { ++waits; });
    EXPECT_EQ(probe.access, ReplaceAccess::busy);
    EXPECT_EQ(probe.error.value(), static_cast<int>(ERROR_SHARING_VIOLATION));
    EXPECT_EQ(waits, 1U);
    std::error_code native;
    EXPECT_FALSE(ulsp::update::replace_binary(target, "new", any, &native));
    EXPECT_EQ(native, std::error_code(ERROR_SHARING_VIOLATION, std::system_category()));
    EXPECT_EQ(slurp(target), "old");
    EXPECT_FALSE(fs::exists(ulsp::update::previous_path(target)));
    EXPECT_EQ(std::distance(fs::directory_iterator(dir.path()), {}), 1);
}
#endif

TEST(EngineUpdateReplace, ReplacesAtomicallyAndKeepsThePrevious) {
    const ulsp::test::TempDir dir;
    const fs::path target = dir.path() / "ulsp";
    spit(target, "old");
    ASSERT_TRUE(ulsp::update::replace_binary(target, "new", any));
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

#if !defined(_WIN32)
// A directory that cannot be brought to the disk is found out after the new binary is in place:
// to say "left unchanged" then sends its reader after an update that is there.
TEST(EngineUpdateReplace, ADirectoryThatCannotBeSyncedIsNoFailure) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root opens any directory";
    }
    const ulsp::test::TempDir dir;
    const fs::path bin = dir.path() / "bin";
    fs::create_directory(bin);
    const fs::path target = bin / "ulsp";
    spit(target, "old");
    fs::permissions(bin, fs::perms::owner_write | fs::perms::owner_exec);
    EXPECT_TRUE(ulsp::update::replace_binary(target, "new", any));
    EXPECT_EQ(slurp(target), "new");
    EXPECT_TRUE(ulsp::update::rollback_binary(target, any));
    EXPECT_EQ(slurp(target), "old");
    fs::permissions(bin, fs::perms::owner_all);
}
#endif

// The binary it refuses may be the second in a row: the one kept from before stays too.
TEST(EngineUpdateReplace, ARefusedBinaryChangesNothing) {
    const ulsp::test::TempDir dir;
    const fs::path target = dir.path() / "ulsp";
    spit(target, "works");
    spit(ulsp::update::previous_path(target), "worked before");
    const auto refused = [&](const fs::path& staged) -> ulsp::core::Result<std::monostate> {
        EXPECT_EQ(slurp(staged), "new");
        EXPECT_EQ(staged.parent_path(), dir.path());
        return ulsp::core::fail(ulsp::core::IoError("test", "does not start", "none"));
    };
    const auto result = ulsp::update::replace_binary(target, "new", refused);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().problem(), "does not start");
    EXPECT_EQ(slurp(target), "works");
    EXPECT_EQ(slurp(ulsp::update::previous_path(target)), "worked before");
    EXPECT_EQ(std::distance(fs::directory_iterator(dir.path()), fs::directory_iterator{}), 2);
}

// An update killed before it was done leaves the new binary beside the old one, every time.
TEST(EngineUpdateReplace, WhatAKilledUpdateStagedGoesWithTheNext) {
    const ulsp::test::TempDir dir;
    const fs::path target = dir.path() / "ulsp";
    spit(target, "old");
    spit(dir.path() / ".ulsp.new-4711", "half of a bina");
    spit(dir.path() / ".ulsp.new-4712.exe", "all of it");
    spit(dir.path() / ".ulsprc", "a person's own");
    ASSERT_TRUE(ulsp::update::replace_binary(target, "new", any));
    std::vector<std::string> left;
    for (const auto& entry : fs::directory_iterator(dir.path())) {
        left.push_back(entry.path().filename().string());
    }
    std::ranges::sort(left);
    EXPECT_EQ(left,
              (std::vector<std::string>{ulsp::update::previous_path(target).filename().string(),
                                        ".ulsprc", "ulsp"}));
}

TEST(EngineUpdateReplace, RollbackSwapsAndASecondRollbackUndoesIt) {
    const ulsp::test::TempDir dir;
    const fs::path target = dir.path() / "ulsp";
    spit(target, "v1");
    ASSERT_TRUE(ulsp::update::replace_binary(target, "v2", any));
    ASSERT_TRUE(ulsp::update::rollback_binary(target, any));
    EXPECT_EQ(slurp(target), "v1");
    EXPECT_EQ(slurp(ulsp::update::previous_path(target)), "v2");
    ASSERT_TRUE(ulsp::update::rollback_binary(target, any));
    EXPECT_EQ(slurp(target), "v2");
}

TEST(EngineUpdateReplace, APreviousBinaryThatIsRefusedReplacesNothing) {
    const ulsp::test::TempDir dir;
    const fs::path target = dir.path() / "ulsp";
    spit(target, "v1");
    ASSERT_TRUE(ulsp::update::replace_binary(target, "v2", any));
    fs::path asked;
    const auto result = ulsp::update::rollback_binary(target, [&](const fs::path& previous) {
        asked = previous;
        return ulsp::core::Result<std::monostate>(
            ulsp::core::fail(ulsp::core::IoError("test", "it does not start", "none")));
    });
    ASSERT_FALSE(result);
    EXPECT_EQ(asked, ulsp::update::previous_path(target));
    EXPECT_EQ(slurp(target), "v2");
    EXPECT_EQ(slurp(asked), "v1");
}

TEST(EngineUpdateReplace, RollbackWithoutAPreviousIsAnError) {
    const ulsp::test::TempDir dir;
    const fs::path target = dir.path() / "ulsp";
    spit(target, "only");
    const auto result = ulsp::update::rollback_binary(target, any);
    ASSERT_FALSE(result);
    EXPECT_EQ(slurp(target), "only");
}

TEST(EngineUpdateReplace, AnUnwritableDirectoryLeavesTheTargetAlone) {
    const auto result = ulsp::update::replace_binary("/nonexistent-dir/ulsp", "new", any);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code(), ulsp::core::ErrorCode::io);
}

/// An install a package manager owns: the one the notice is for.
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

    auto automatic = due_inputs(version);
    automatic.updates_itself = true;
    EXPECT_FALSE(ulsp::update::notice_due(automatic)) << "the release is news to nobody";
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

} // namespace
