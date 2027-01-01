// Who may enter a directory that a move makes: nobody who could not enter the old one, whatever the
// directory it is made in would give it. The files in it may be open to everybody.
#include "edit/file_access_posix.hpp"
#include "edit_files.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/edit/move_files.hpp"
#include "linux_process.hpp"

#include <gtest/gtest.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h first: it needs its types.
#include <sddl.h>

#include <filesystem>
#include <optional>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// Whether the directory `path` lets in this account and nobody else but the system's own.
bool is_closed(const fs::path& path) {
    const auto held = ulsp::core::own_handle(
        ::CreateFileW(path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    return held && ulsp::core::owner_controls_recovery(held.get(), true);
}

/// Makes a directory that everybody may enter, and all that is made in it.
void make_open(const fs::path& path) {
    PSECURITY_DESCRIPTOR rules = nullptr;
    ASSERT_NE(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                  L"D:P(A;OICI;FA;;;WD)", SDDL_REVISION_1, &rules, nullptr),
              0);
    const ulsp::core::WinLocal held(rules);
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), held.get(), FALSE};
    ASSERT_NE(::CreateDirectoryW(path.c_str(), &attributes), 0);
}

// What is made in the place that it goes to is open to whom that lets in.
TEST(EngineMovedDirectoryAccess, ItHasTheListOfTheOldOne) {
    const ulsp::test::TempDir dir;
    const auto root = dir.path();
    ASSERT_FALSE(ulsp::core::create_private_directories(root / "src"));
    ASSERT_TRUE(is_closed(root / "src"));
    fs::create_directories(root / "src/deep");
    dir.write("src/deep/a.ts", "a");
    make_open(root / "shared");
    ASSERT_FALSE(is_closed(root / "shared"));
    const std::vector<ulsp::edit::FileMove> files{
        {root / "src/deep/a.ts", root / "shared/src/deep/a.ts", "a", std::nullopt}};
    const std::vector<ulsp::edit::DirectoryMove> directories{
        {root / "src/deep", root / "shared/src/deep"}, {root / "src", root / "shared/src"}};
    const auto out = ulsp::edit::move_files(root, files, {}, directories);
    EXPECT_TRUE(out.moved) << (out.blocked.empty() ? "" : out.blocked[0].problem);
    EXPECT_EQ(ulsp::test::slurp(root / "shared/src/deep/a.ts"), "a");
    EXPECT_FALSE(fs::exists(root / "src"));
    EXPECT_TRUE(is_closed(root / "shared/src"));
}

} // namespace
#else
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#if defined(__linux__)
#include <sys/xattr.h>

#include <array>
#include <cerrno>
#include <cstdint>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::edit::DirectoryMove;
using ulsp::edit::FileMove;

struct stat info_of(const fs::path& path) {
    struct stat info {};

    EXPECT_EQ(::stat(path.c_str(), &info), 0) << path;
    return info;
}

/// A group that this account may give a file, and not `one`; nullopt: it is in no other.
std::optional<gid_t> group_beside(gid_t one) {
    if (::geteuid() == 0) {
        return one + 1;
    }
    std::vector<gid_t> all(static_cast<std::size_t>(std::max(::getgroups(0, nullptr), 0)));
    const auto count = ::getgroups(static_cast<int>(all.size()), all.data());
    all.resize(static_cast<std::size_t>(std::max(count, 0)));
    const auto it = std::ranges::find_if(all, [&](gid_t each) { return each != one; });
    return it == all.end() ? std::nullopt : std::optional(*it);
}

class EngineMovedDirectoryAccess : public ::testing::Test {
protected:
    void SetUp() override {
        dir_.write("src/deep/a.ts", "a");
        ASSERT_EQ(::chmod(at("src/deep").c_str(), 0700), 0);
        ASSERT_EQ(::chmod(at("src").c_str(), 0750), 0);
        fs::create_directory(at("shared"));
    }

    fs::path at(const std::string& path) const { return dir_.path() / path; }

    void move_into_shared() const {
        const std::vector<FileMove> files{
            {at("src/deep/a.ts"), at("shared/src/deep/a.ts"), "a", std::nullopt}};
        const std::vector<DirectoryMove> directories{{at("src/deep"), at("shared/src/deep")},
                                                     {at("src"), at("shared/src")}};
        const auto out = ulsp::edit::move_files(dir_.path(), files, {}, directories);
        EXPECT_TRUE(out.moved) << (out.blocked.empty() ? "" : out.blocked[0].problem);
        EXPECT_TRUE(out.left.empty()) << out.left[0].why;
        EXPECT_EQ(ulsp::test::slurp(at("shared/src/deep/a.ts")), "a");
        EXPECT_EQ(info_of(at("shared/src")).st_mode & 0777U, 0750U);
        EXPECT_EQ(info_of(at("shared/src/deep")).st_mode & 0777U, 0700U);
    }

    const ulsp::test::TempDir dir_;
};

TEST_F(EngineMovedDirectoryAccess, ItHasTheGroupOfTheOldOneAndNotThatOfItsNewPlace) {
    const auto group = info_of(at("src")).st_gid;
    const auto other = group_beside(group);
    if (!other) {
        GTEST_SKIP() << "this account is in one group alone";
    }
    ASSERT_EQ(::chown(at("shared").c_str(), ::geteuid(), *other), 0);
    ASSERT_EQ(::chmod(at("shared").c_str(), 02775), 0);
    move_into_shared();
    EXPECT_EQ(info_of(at("shared/src")).st_gid, group);
    EXPECT_EQ(info_of(at("shared/src/deep")).st_gid, group);
}

// Only root gives a directory away. Anybody else would make it their own: the old owner of one that
// is closed to others could not enter it again.
TEST_F(EngineMovedDirectoryAccess, ItHasTheOwnerOfTheOldOne) {
    if (::geteuid() != 0) {
        GTEST_SKIP() << "only root can give a directory another owner";
    }
    constexpr uid_t somebody = 12345;
    ASSERT_EQ(::chown(at("src").c_str(), somebody, info_of(at("src")).st_gid), 0);
    ASSERT_EQ(::chown(at("src/deep").c_str(), somebody, info_of(at("src/deep")).st_gid), 0);
    move_into_shared();
    EXPECT_EQ(info_of(at("shared/src")).st_uid, somebody);
    EXPECT_EQ(info_of(at("shared/src/deep")).st_uid, somebody);
}

TEST_F(EngineMovedDirectoryAccess, OneOfAnotherOwnerIsNotMadeOurs) {
    const auto roots = info_of("/");
    if (roots.st_uid == ::geteuid() || (roots.st_mode & 0777U) == 0777U) {
        GTEST_SKIP() << "`/` is ours, or everybody's";
    }
    EXPECT_TRUE(ulsp::edit::detail::give_access({}, "/", at("shared")))
        << "its owner may do there what others may not";
    // Where everybody may do the same, it says nothing whose it is.
    ASSERT_EQ(::chmod(at("src").c_str(), 0777), 0);
    EXPECT_FALSE(ulsp::edit::detail::give_access({}, at("src"), at("shared")));
    EXPECT_EQ(info_of(at("shared")).st_mode & 0777U, 0777U);
}

// Everybody may write there, and its owner alone may take out what others have put in it.
TEST_F(EngineMovedDirectoryAccess, OneLikeTmpKeepsItsOwnerOrStays) {
    const auto tmp = info_of("/tmp");
    if (tmp.st_uid == ::geteuid() || (tmp.st_mode & 07777U) != 01777U) {
        GTEST_SKIP() << "/tmp is ours, or not everybody's";
    }
    EXPECT_TRUE(ulsp::edit::detail::give_access({}, "/tmp", at("shared")));
}

#if defined(__linux__)
/// Whether give_access() from src to shared is refused where the kernel answers `call` with
/// `error`, 0: as if it had done it. nullopt: no such process can be had.
std::optional<bool> is_refused(const ulsp::test::TempDir& dir, long call, int error) {
    using ulsp::test::Ended;
    using ulsp::test::Went;
    constexpr int never = 1000;
    const auto ended = ulsp::test::kill_before_change(never, [&] {
        if (!ulsp::test::refuse(call, error)) {
            return Went::nowhere;
        }
        const auto refused =
            ulsp::edit::detail::give_access({}, dir.path() / "src", dir.path() / "shared");
        return refused == std::errc::operation_not_permitted ? Went::well : Went::wrong;
    });
    return ended == Ended::not_traced ? std::nullopt : std::optional(ended == Ended::by_itself);
}

// chmod drops that bit for who is not in the group, and says nothing. What is made there later
// would have the group of whoever makes it.
TEST_F(EngineMovedDirectoryAccess, OneThatHandsOnItsGroupDoesSoOrStays) {
    ASSERT_EQ(::chmod(at("shared").c_str(), 0770), 0);
    ASSERT_EQ(::chmod(at("src").c_str(), 02770), 0);
    const auto dropped = is_refused(dir_, SYS_fchmod, 0);
    if (!dropped) {
        GTEST_SKIP() << "this system refuses no call for a process, or lets none be watched";
    }
    EXPECT_TRUE(*dropped);
    EXPECT_FALSE(ulsp::edit::detail::give_access({}, at("src"), at("shared")));
    EXPECT_NE(info_of(at("shared")).st_mode & S_ISGID, 0U);

    // Nor is another group the same for it where everybody may do all.
    const auto other = group_beside(info_of(at("shared")).st_gid);
    if (!other) {
        GTEST_SKIP() << "this account is in one group alone";
    }
    ASSERT_EQ(::chown(at("src").c_str(), ::geteuid(), *other), 0);
    ASSERT_EQ(::chmod(at("src").c_str(), 02777), 0);
    EXPECT_EQ(is_refused(dir_, SYS_fchown, EPERM), true);
}

constexpr const char* access_list = "system.posix_acl_access";
constexpr const char* default_list = "system.posix_acl_default"; // of what is made in it

using List = std::array<std::uint32_t, 11>;

/// user::rwx, user:12345:`somebody`, group::r-x, mask::`mask`, other::---
constexpr List list_of(std::uint32_t somebody, std::uint32_t mask) {
    constexpr std::uint32_t no_id = 0xffffffff;
    return {2,     0x00070001, no_id, 0x00000002 | somebody << 16U,
            12345, 0x00050004, no_id, 0x00000010 | mask << 16U,
            no_id, 0x00000020, no_id};
}

/// False: this disk has none.
bool give(const fs::path& path, const char* name, const List& list) {
    const bool given = ::setxattr(path.c_str(), name, list.data(), sizeof(list), 0) == 0;
    EXPECT_TRUE(given || errno == ENOTSUP) << path;
    return given;
}

/// nullopt: it has none.
std::optional<List> list_at(const fs::path& path, const char* name) {
    List list{};
    const auto size = ::getxattr(path.c_str(), name, list.data(), sizeof(list));
    EXPECT_TRUE(size == sizeof(list) || (size < 0 && errno == ENODATA)) << path;
    return size < 0 ? std::nullopt : std::optional(list);
}

// The mode of a directory with a list shows its mask: what it lets one user do is not in it. Nor do
// the files that are made in it later let that one in.
TEST_F(EngineMovedDirectoryAccess, ItHasNoListFromItsNewPlace) {
    if (!give(at("shared"), default_list, list_of(7, 7))) {
        GTEST_SKIP() << "the temp filesystem has no POSIX ACLs";
    }
    move_into_shared();
    for (const auto* made : {"shared/src", "shared/src/deep"}) {
        EXPECT_FALSE(list_at(at(made), access_list)) << made;
        EXPECT_FALSE(list_at(at(made), default_list)) << made;
    }
}

// Whom the old one keeps out is not in the mode either.
TEST_F(EngineMovedDirectoryAccess, ItHasTheListsOfTheOldOne) {
    const auto kept_out = list_of(0, 5);
    const auto later = list_of(0, 7);
    if (!give(at("src"), access_list, kept_out)) {
        GTEST_SKIP() << "the temp filesystem has no POSIX ACLs";
    }
    ASSERT_TRUE(give(at("src"), default_list, later));
    ASSERT_TRUE(give(at("shared"), default_list, list_of(7, 7)));
    move_into_shared();
    EXPECT_EQ(list_at(at("shared/src"), access_list), kept_out);
    EXPECT_EQ(list_at(at("shared/src"), default_list), later);
    EXPECT_FALSE(list_at(at("shared/src/deep"), access_list));
    EXPECT_FALSE(list_at(at("shared/src/deep"), default_list));
}
#endif

} // namespace
#endif
