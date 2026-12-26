// Config publication with a real filesystem and a save in the capture gap.
#include "../core/temp_dir.hpp"
#include "../core/umask.hpp"
#include "install/config_publication.hpp"
#include "install/config_recovery.hpp"
#ifdef _WIN32
#include "engine/core/handles.hpp"
#endif

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>

#ifdef _WIN32
#include <windows.h>
// The security headers require the Windows base types.
#include <aclapi.h>
#include <sddl.h>
#endif

namespace {

namespace fs = std::filesystem;

class ConfigPublicationTest : public ulsp::test::StagingUmaskTest {};

INSTANTIATE_TEST_SUITE_P(Umask, ConfigPublicationTest, ulsp::test::umasks());

std::string slurp(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::stringstream bytes;
    bytes << input.rdbuf();
    return bytes.str();
}

TEST_P(ConfigPublicationTest, AConcurrentSaveAfterCaptureIsNeverReplaced) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "before");
    ulsp::install::ConfigPublication save(file, "installed");
    ASSERT_TRUE(save.capture("before"));

    const auto editor = temp.write("editor.tmp", "concurrent settings");
    fs::rename(editor, file);

    const auto done = save.finish();
    ASSERT_FALSE(done);
    EXPECT_EQ(slurp(file), "concurrent settings");
}

// The swap takes out a save made after the last check: it goes back, whole.
TEST_P(ConfigPublicationTest, ASaveBetweenTheCheckAndTheSwapGoesBack) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "before");
    {
        ulsp::install::ConfigPublication save(file, "installed");
        ASSERT_TRUE(save.capture("before"));
        const auto done = save.publish(
            [&] { fs::rename(temp.write("editor.tmp", "concurrent settings"), file); });
        ASSERT_FALSE(done);
        EXPECT_NE(done.error().problem().find("changed while"), std::string::npos)
            << done.error().what();
    }
    EXPECT_EQ(slurp(file), "concurrent settings");
    EXPECT_EQ(std::distance(fs::directory_iterator(temp.path()), {}), 1) << "nothing is left";
}

TEST_P(ConfigPublicationTest, AReplacedConfigIsNeverWithoutItsName) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "before");
    ulsp::install::ConfigPublication save(file, "installed");
    EXPECT_EQ(slurp(file), "before");
    ASSERT_TRUE(save.capture("before"));
    EXPECT_EQ(slurp(file), "before");
    ASSERT_TRUE(save.publish([&] { EXPECT_EQ(slurp(file), "before"); }));
    EXPECT_EQ(slurp(file), "installed");
    EXPECT_EQ(slurp(save.backup()), "before");
}

TEST_P(ConfigPublicationTest, AConcurrentSaveAfterCaptureIsNeverDeleted) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "installed");
    ulsp::install::ConfigPublication removal(file, std::nullopt);
    ASSERT_TRUE(removal.capture("installed"));
    temp.write("settings.json", "concurrent settings");

    ASSERT_FALSE(removal.finish());
    EXPECT_EQ(slurp(removal.backup()), "installed");
    EXPECT_EQ(slurp(file), "concurrent settings");
}

TEST_P(ConfigPublicationTest, AConflictCapturedBeforePublicationIsRestored) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "concurrent settings");
    ulsp::install::ConfigPublication save(file, "installed");

    const auto captured = save.capture("before");
    ASSERT_FALSE(captured);
    EXPECT_EQ(slurp(file), "concurrent settings");
}

TEST_P(ConfigPublicationTest, AStagingDirectoryTellsWhetherItsFileWasPublished) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "before");
    const auto retention = temp.path() / "recoveries";
    std::optional<ulsp::install::ConfigPublication> save;
    save.emplace(file, "installed", retention, "operation");
    const auto staging = save->staging();
    const std::string identity(save->identity());
    EXPECT_FALSE(ulsp::install::was_published(staging, identity));
    ASSERT_TRUE(save->capture("before"));
    ASSERT_TRUE(save->publish());
    save.reset(); // ended before settle(); while it lives, Windows locks the directory's name
    EXPECT_TRUE(ulsp::install::was_published(staging, identity));
    EXPECT_FALSE(ulsp::install::was_published(staging, ""));

    EXPECT_EQ(ulsp::install::clear_staging(temp.path(), "another", retention), "");
    EXPECT_TRUE(fs::exists(staging));
    const auto notes = ulsp::install::clear_staging(temp.path(), "operation", retention);
    EXPECT_NE(notes.find("kept a previous configuration"), std::string::npos) << notes;
    EXPECT_FALSE(fs::exists(staging));
    EXPECT_FALSE(ulsp::install::was_published(staging, identity));
    EXPECT_EQ(slurp(file), "installed");
}

TEST_P(ConfigPublicationTest, AHalfClearedStagingDirectoryProvesNothing) {
    ulsp::test::TempDir temp;
    ulsp::install::ConfigPublication save(temp.path() / "settings.json", "installed");
    fs::rename(save.staging() / "stage", save.staging() / "clearing"); // a cleanup's first step
    EXPECT_FALSE(ulsp::install::was_published(save.staging(), save.identity()));
}

#ifndef _WIN32
TEST_P(ConfigPublicationTest, ConfigPublicationKeepsTheOriginalMode) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "before");
    const auto mode = fs::perms::owner_read | fs::perms::owner_write;
    fs::permissions(file, mode);
    ulsp::install::ConfigPublication save(file, "installed");
    ASSERT_TRUE(save.capture("before"));
    ASSERT_TRUE(save.finish());
    EXPECT_EQ(fs::status(file).permissions(), mode);
    EXPECT_EQ(slurp(file), "installed");
}
#else
TEST_P(ConfigPublicationTest, KeepsAdministratorsOwnershipOnWindows) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "before");
    PSECURITY_DESCRIPTOR raw = nullptr;
    ASSERT_NE(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                  L"O:BAD:P(A;;FA;;;BA)(A;;FA;;;SY)", SDDL_REVISION_1, &raw, nullptr),
              FALSE);
    const ulsp::core::Handle<void, ::LocalFree> security(raw);
    PSID administrators = nullptr;
    BOOL defaulted = FALSE;
    BOOL enabled = FALSE;
    ASSERT_NE(::GetSecurityDescriptorOwner(security.get(), &administrators, &defaulted), FALSE);
    ASSERT_NE(::CheckTokenMembership(nullptr, administrators, &enabled), FALSE);
    if (!enabled) {
        GTEST_SKIP() << "The token does not have the Administrators group enabled";
    }
    constexpr auto flags = OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    ASSERT_NE(::SetFileSecurityW(file.c_str(), flags | PROTECTED_DACL_SECURITY_INFORMATION,
                                 security.get()),
              FALSE);
    const auto acl = [&](std::wstring& sddl) {
        PSID owner = nullptr;
        PSECURITY_DESCRIPTOR actual = nullptr;
        auto name = file.wstring();
        ASSERT_EQ(::GetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT, flags, &owner, nullptr,
                                          nullptr, nullptr, &actual),
                  ERROR_SUCCESS);
        const ulsp::core::Handle<void, ::LocalFree> held(actual);
        ASSERT_NE(::EqualSid(owner, administrators), FALSE);
        LPWSTR text = nullptr;
        ASSERT_NE(::ConvertSecurityDescriptorToStringSecurityDescriptorW(
                      held.get(), SDDL_REVISION_1, flags, &text, nullptr),
                  FALSE);
        const ulsp::core::Handle<wchar_t, ::LocalFree> spelling(text);
        sddl = spelling.get();
        // AI marks a file made where rules are inherited. A protected list (P) inherits none.
        if (const auto at = sddl.find(L"D:PAI"); at != std::wstring::npos) {
            sddl.erase(at + 3, 2);
        }
    };
    std::wstring before;
    ASSERT_NO_FATAL_FAILURE(acl(before));

    ulsp::install::ConfigPublication save(file, "installed");
    const auto captured = save.capture("before");
    ASSERT_TRUE(captured) << captured.error().what();
    const auto done = save.finish();
    ASSERT_TRUE(done) << done.error().what();
    std::wstring after;
    ASSERT_NO_FATAL_FAILURE(acl(after));
    EXPECT_EQ(after, before);
    EXPECT_EQ(slurp(file), "installed");
}

TEST_P(ConfigPublicationTest, RefusesACaptureThatItCouldNotRecover) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "before");
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    ASSERT_NE(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                  L"D:P(A;;GA;;;OW)(A;;GWGR;;;WD)", SDDL_REVISION_1, &descriptor, nullptr),
              FALSE);
    const auto configured = ::SetFileSecurityW(
        file.c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, descriptor);
    ::LocalFree(descriptor);
    ASSERT_NE(configured, FALSE);

    ulsp::install::ConfigPublication save(file, "installed");
    const auto captured = save.capture("before");
    ASSERT_FALSE(captured);
    EXPECT_NE(std::string(captured.error().what()).find("cannot safely recover"),
              std::string::npos);
    EXPECT_EQ(slurp(file), "before");
}
#endif

} // namespace
