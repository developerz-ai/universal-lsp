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
// The mode of a directory with a list shows its mask: what it lets one user do is not in it.
TEST_F(EngineMovedDirectoryAccess, ItHasNoListFromItsNewPlace) {
    constexpr std::uint32_t no_id = 0xffffffff;
    constexpr std::uint32_t somebody = 12345;
    // user::rwx, user:12345:rwx, group::r-x, mask::rwx, other::---
    const std::array<std::uint32_t, 11> list{2,        0x00070001, no_id, 0x00070002,
                                             somebody, 0x00050004, no_id, 0x00070010,
                                             no_id,    0x00000020, no_id};
    if (::setxattr(at("shared").c_str(), "system.posix_acl_default", list.data(), sizeof(list),
                   0) != 0) {
        ASSERT_EQ(errno, ENOTSUP);
        GTEST_SKIP() << "the temp filesystem has no POSIX ACLs";
    }
    move_into_shared();
    for (const auto* made : {"shared/src", "shared/src/deep"}) {
        EXPECT_EQ(::getxattr(at(made).c_str(), "system.posix_acl_access", nullptr, 0), -1) << made;
        EXPECT_EQ(errno, ENODATA) << made;
    }
}
#endif

} // namespace
#endif
