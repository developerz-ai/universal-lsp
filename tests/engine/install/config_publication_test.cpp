// Config publication with a real filesystem and a save in the capture gap.
#include "../core/temp_dir.hpp"
#include "install/config_publication.hpp"
#ifdef _WIN32
#include "engine/core/handles.hpp"
#endif

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
// The security headers require the Windows base types.
#include <aclapi.h>
#include <sddl.h>
#endif

namespace {

namespace fs = std::filesystem;

std::string slurp(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::stringstream bytes;
    bytes << input.rdbuf();
    return bytes.str();
}

TEST(ConfigPublicationTest, AConcurrentSaveAfterCaptureIsNeverReplaced) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "before");
    ulsp::install::ConfigPublication save(file, "installed");
    ASSERT_TRUE(save.capture("before"));

    const auto editor = temp.write("editor.tmp", "concurrent settings");
    fs::rename(editor, file);

    const auto done = save.finish();
    ASSERT_FALSE(done);
    EXPECT_EQ(slurp(file), "concurrent settings");
    EXPECT_EQ(slurp(save.backup()), "before");
}

TEST(ConfigPublicationTest, AConcurrentSaveAfterCaptureIsNeverDeleted) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "installed");
    ulsp::install::ConfigPublication removal(file, std::nullopt);
    ASSERT_TRUE(removal.capture("installed"));
    temp.write("settings.json", "concurrent settings");

    ASSERT_FALSE(removal.finish());
    EXPECT_EQ(slurp(removal.backup()), "installed");
    EXPECT_EQ(slurp(file), "concurrent settings");
}

TEST(ConfigPublicationTest, AConflictCapturedBeforePublicationIsRestored) {
    ulsp::test::TempDir temp;
    const auto file = temp.write("settings.json", "concurrent settings");
    ulsp::install::ConfigPublication save(file, "installed");

    const auto captured = save.capture("before");
    ASSERT_FALSE(captured);
    EXPECT_EQ(slurp(file), "concurrent settings");
}

#ifndef _WIN32
TEST(ConfigPublicationTest, ConfigPublicationKeepsTheOriginalMode) {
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
TEST(ConfigPublicationTest, KeepsAdministratorsOwnershipOnWindows) {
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

TEST(ConfigPublicationTest, RefusesACaptureThatItCouldNotRecover) {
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
