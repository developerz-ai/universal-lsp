// Files ulsp creates and reads where somebody else may have put something first:
// a link, a FIFO, a file that appears between a check and an open.
#include "engine/core/owned_file.hpp"
#include "engine/core/private_dir.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#if defined(__linux__)
#include <sys/xattr.h>
#endif
#if defined(__APPLE__)
#include <membership.h>
#include <sys/acl.h>
#endif
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::core::FileExists;
using ulsp::core::NewFile;
using ulsp::core::OwnedDir;
using ulsp::core::Part;
using ulsp::core::read_regular_file;
using ulsp::test::TempDir;

std::string slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

TEST(EngineOwnedFile, ANewFileIsWrittenAndClosed) {
    const TempDir dir;
    {
        NewFile file(dir.path() / "a.md");
        file.write("one ");
        file.write("two");
        file.close();
    }
    EXPECT_EQ(slurp(dir.path() / "a.md"), "one two");
#if !defined(_WIN32)
    struct stat st {};

    ASSERT_EQ(::stat((dir.path() / "a.md").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777U, 0600U);
#endif
}

TEST(EngineOwnedFile, ANewFileNeverOpensWhatIsAlreadyThere) {
    const TempDir dir;
    std::ofstream(dir.path() / "kept") << "kept";
    EXPECT_THROW(NewFile(dir.path() / "kept"), FileExists);
    EXPECT_EQ(slurp(dir.path() / "kept"), "kept");
#if !defined(_WIN32)
    fs::create_symlink(dir.path() / "kept", dir.path() / "link");
    EXPECT_THROW(NewFile(dir.path() / "link"), FileExists);
    EXPECT_EQ(slurp(dir.path() / "kept"), "kept");
    fs::create_symlink(dir.path() / "nowhere", dir.path() / "dangling");
    EXPECT_THROW(NewFile(dir.path() / "dangling"), FileExists);
    EXPECT_FALSE(fs::exists(dir.path() / "nowhere")) << "a dangling link creates its target";
#endif
    EXPECT_THROW(NewFile(dir.path() / "no-dir" / "a"), ulsp::core::IoError);
}

TEST(EngineOwnedFile, OnlyARegularFileIsRead) {
    const TempDir dir;
    std::ofstream(dir.path() / "a") << "0123456789";
    EXPECT_EQ(read_regular_file(dir.path() / "a", 4), "0123");
    EXPECT_EQ(read_regular_file(dir.path() / "a", 64), "0123456789");
    EXPECT_EQ(read_regular_file(dir.path() / "none", 64), std::nullopt);
    EXPECT_EQ(read_regular_file(dir.path(), 64), std::nullopt);
#if !defined(_WIN32)
    fs::create_symlink(dir.path() / "a", dir.path() / "link");
    EXPECT_EQ(read_regular_file(dir.path() / "link", 64), std::nullopt);
    // No writer will ever come: a blocking open would hang this test.
    ASSERT_EQ(::mkfifo((dir.path() / "fifo").c_str(), 0600), 0);
    EXPECT_EQ(read_regular_file(dir.path() / "fifo", 64), std::nullopt);
#endif
}

TEST(EngineOwnedFile, TheTailOfAFileIsItsLastBytes) {
    const TempDir dir;
    std::ofstream(dir.path() / "a") << "0123456789";
    EXPECT_EQ(read_regular_file(dir.path() / "a", 4, Part::tail), "6789");
    EXPECT_EQ(read_regular_file(dir.path() / "a", 64, Part::tail), "0123456789");
#if !defined(_WIN32)
    ASSERT_EQ(::mkfifo((dir.path() / "fifo").c_str(), 0600), 0);
    EXPECT_EQ(read_regular_file(dir.path() / "fifo", 64, Part::tail), std::nullopt);
#endif
}

#if !defined(_WIN32)
// The directory as ulsp makes its own: ours, writable by nobody else.
fs::path private_dir(const fs::path& path) {
    fs::create_directories(path);
    fs::permissions(path, fs::perms::owner_all);
    return path;
}
#endif

bool any_name(std::string_view /*name*/) {
    return true;
}

/// The directory, opened: a test that cannot open it stops here.
OwnedDir opened(const fs::path& path) {
    std::optional<OwnedDir> dir = OwnedDir::open(path);
    if (!dir) {
        ADD_FAILURE() << "cannot open " << path;
        std::abort();
    }
    return std::move(*dir);
}

TEST(EngineOwnedDir, EverythingInItGoesThroughTheHandle) {
    const TempDir scratch;
    const auto dir = scratch.path() / "d";
#if defined(_WIN32)
    ASSERT_FALSE(ulsp::core::create_private_directories(dir));
#else
    private_dir(dir);
#endif
    const OwnedDir owned = opened(dir);
    owned.replace("told", "first");
    owned.replace("told", "second");
    EXPECT_EQ(owned.read("told", 64), "second");
    std::ofstream(dir / "b") << "b";
    EXPECT_EQ(owned.regular_files(any_name), (std::vector<std::string>{"b", "told"}))
        << "no staged file is left behind";
    owned.remove("b");
    EXPECT_FALSE(fs::exists(dir / "b"));
    EXPECT_EQ(owned.read("b", 64), std::nullopt);
}

#if !defined(_WIN32)
TEST(EngineOwnedDir, ALinkOrADirectoryOthersCanWriteIsNotOpened) {
    const TempDir scratch;
    const auto real = private_dir(scratch.path() / "real");
    fs::create_directory_symlink(real, scratch.path() / "link");
    EXPECT_FALSE(OwnedDir::open(scratch.path() / "link").has_value());
    const auto shared = private_dir(scratch.path() / "shared");
    fs::permissions(shared, fs::perms::group_write, fs::perm_options::add);
    EXPECT_FALSE(OwnedDir::open(shared).has_value());
    EXPECT_FALSE(OwnedDir::open(scratch.path() / "none").has_value());
}

TEST(EngineOwnedDir, ItsLinksAndFifosAreNeitherListedReadNorFollowed) {
    const TempDir scratch;
    const auto dir = private_dir(scratch.path() / "d");
    std::ofstream(scratch.path() / "victim") << "victim";
    fs::create_symlink(scratch.path() / "victim", dir / "told");
    ASSERT_EQ(::mkfifo((dir / "fifo").c_str(), 0600), 0);
    const OwnedDir owned = opened(dir);
    EXPECT_TRUE(owned.regular_files(any_name).empty());
    EXPECT_EQ(owned.read("told", 64), std::nullopt);
    EXPECT_EQ(owned.read("fifo", 64), std::nullopt) << "and returns at once";
    owned.replace("told", "mine");
    EXPECT_EQ(slurp(scratch.path() / "victim"), "victim");
    EXPECT_FALSE(fs::is_symlink(dir / "told"));
    EXPECT_EQ(slurp(dir / "told"), "mine");
}

// What the predicate refuses is never looked at: a FIFO it refuses is not even
// stat'ed, and a FIFO it accepts is still not a regular file.
TEST(EngineOwnedDir, TheNamePredicateComesFirst) {
    const TempDir scratch;
    const auto dir = private_dir(scratch.path() / "d");
    std::ofstream(dir / "a.txt") << "a";
    std::ofstream(dir / "b.log") << "b";
    ASSERT_EQ(::mkfifo((dir / "c.txt").c_str(), 0600), 0);
    const OwnedDir owned = opened(dir);
    std::vector<std::string> seen;
    const auto names = owned.regular_files([&](std::string_view name) {
        seen.emplace_back(name);
        return name.ends_with(".txt");
    });
    EXPECT_EQ(names, std::vector<std::string>{"a.txt"});
    EXPECT_NE(std::ranges::find(seen, "b.log"), seen.end());
}

TEST(EngineOwnedDir, ANameReachingOutsideIsRefused) {
    const TempDir scratch;
    const auto dir = private_dir(scratch.path() / "d");
    std::ofstream(scratch.path() / "outside") << "theirs";
    const OwnedDir owned = opened(dir);
    EXPECT_EQ(owned.read("../outside", 64), std::nullopt);
    owned.remove("../outside");
    EXPECT_TRUE(fs::exists(scratch.path() / "outside"));
    EXPECT_THROW(owned.replace("../outside", "mine"), ulsp::core::IoError);
    EXPECT_EQ(slurp(scratch.path() / "outside"), "theirs");
}

#if defined(__linux__)
// A POSIX ACL entry granting another account write access raises the ACL mask,
// which is what the group bits of the mode show: the mode check refuses it.
TEST(EngineOwnedDir, ALinuxAclGrantingOthersWriteIsSeenInTheMode) {
    const TempDir scratch;
    const auto dir = private_dir(scratch.path() / "d");

    struct Entry {
        std::uint16_t tag;
        std::uint16_t perm;
        std::uint32_t id;
    };

    struct Acl {
        std::uint32_t version = 2;
        std::array<Entry, 5> entries{};
    } acl;

    acl.entries = {Entry{0x01, 7, UINT32_MAX}, Entry{0x02, 7, 4242}, Entry{0x04, 0, UINT32_MAX},
                   Entry{0x10, 7, UINT32_MAX}, Entry{0x20, 0, UINT32_MAX}};
    if (::setxattr(dir.c_str(), "system.posix_acl_access", &acl, sizeof(acl), 0) != 0) {
        GTEST_SKIP() << "no POSIX ACLs on this filesystem";
    }
    EXPECT_FALSE(OwnedDir::open(dir).has_value());
}
#endif

#if defined(__APPLE__)
// A 0700 directory whose extended ACL allows writing: the mode bits do not show
// it, so the ACL is read on the opened handle. Any allowing entry is refused.
TEST(EngineOwnedDir, AMacAclAllowingAnythingIsRefused) {
    const TempDir scratch;
    const auto dir = private_dir(scratch.path() / "d");
    acl_t acl = ::acl_init(1);
    acl_entry_t entry = nullptr;
    acl_permset_t perms = nullptr;
    uuid_t everyone{};
    ASSERT_EQ(::mbr_gid_to_uuid(12, everyone), 0); // the group "everyone"
    ASSERT_EQ(::acl_create_entry(&acl, &entry), 0);
    ASSERT_EQ(::acl_set_tag_type(entry, ACL_EXTENDED_ALLOW), 0);
    ASSERT_EQ(::acl_set_qualifier(entry, everyone), 0);
    ASSERT_EQ(::acl_get_permset(entry, &perms), 0);
    ASSERT_EQ(::acl_add_perm(perms, ACL_ADD_FILE), 0);
    ASSERT_EQ(::acl_set_permset(entry, perms), 0);
    const int set = ::acl_set_file(dir.c_str(), ACL_TYPE_EXTENDED, acl);
    ::acl_free(acl);
    ASSERT_EQ(set, 0);
    EXPECT_FALSE(OwnedDir::open(dir).has_value());
}
#endif

// The handle is the directory: renaming its name to a link elsewhere afterwards
// moves nothing that is read or removed through it.
TEST(EngineOwnedDir, ANameSwappedAfterOpeningChangesNothing) {
    const TempDir scratch;
    const auto dir = private_dir(scratch.path() / "d");
    const auto elsewhere = private_dir(scratch.path() / "elsewhere");
    std::ofstream(elsewhere / "x") << "theirs";
    std::ofstream(dir / "x") << "ours";
    const OwnedDir owned = opened(dir);
    fs::rename(dir, scratch.path() / "moved");
    fs::create_directory_symlink(elsewhere, dir);
    EXPECT_EQ(owned.read("x", 64), "ours");
    owned.remove("x");
    EXPECT_EQ(slurp(elsewhere / "x"), "theirs");
}
#endif

} // namespace
