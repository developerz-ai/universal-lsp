// Who may enter a directory that a move makes: nobody who could not enter the old one, whatever the
// directory it is made in would give it. The files in it may be open to everybody.
#include "edit_files.hpp"
#include "engine/edit/move_files.hpp"

#include <gtest/gtest.h>

#if !defined(_WIN32)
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

#if defined(__linux__)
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
