#include "../core/temp_dir.hpp"
#include "cache/marker_files.hpp"
#include "engine/cache/marker.hpp"

#include <gtest/gtest.h>

#if defined(__linux__)
#include "../../support/no_rename_flags.hpp"
#include "cache/marker_posix.hpp"

#include <linux/magic.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

TEST(EngineMarker, FirstPublicationPreparesTheDirectoryBeforeExposingIt) {
    for (const auto mask : {0177U, 0102U, 0277U}) {
        SCOPED_TRACE(mask);
        const TempDir checkout;
        fs::permissions(checkout.path(), fs::perms::owner_all);
        const auto directory = checkout.path() / ".ulsp";
        const auto previous = ::umask(mask);
        bool prepared = false;
        const cache::detail::MarkerHooks interrupted{
            .next_temp_name = {},
            .staged = {},
            .preparing_directory =
                [&] {
                    EXPECT_FALSE(fs::exists(directory));
                    prepared = true;
                    throw core::IoError("marker test", "interrupted preparation",
                                        "retry the write");
                },
        };
        EXPECT_THROW(cache::detail::write_marker_files(checkout.path(), "{}\n", interrupted),
                     core::IoError);
        EXPECT_TRUE(prepared);
        EXPECT_TRUE(fs::is_empty(checkout.path()));

        EXPECT_NO_THROW(cache::write_marker(checkout.path(), {}));
        const auto kept = ::umask(previous);
        EXPECT_EQ(kept, mask);
        EXPECT_TRUE(cache::read_marker(checkout.path()).marker.has_value());
        EXPECT_EQ(fs::status(directory).permissions() & fs::perms::all,
                  static_cast<fs::perms>((0777U & ~mask) | 0700U));
    }
}

TEST(EngineMarker, FirstPublicationRestartsAfterTheWriterExits) {
    const TempDir checkout;
    fs::permissions(checkout.path(), fs::perms::owner_all);
    const cache::detail::MarkerHooks interrupted{
        .next_temp_name = {},
        .staged = {},
        .preparing_directory = [] { ::_exit(23); },
    };
    EXPECT_EXIT(
        {
            ::umask(0277);
            cache::detail::write_marker_files(checkout.path(), "{}\n", interrupted);
            ::_exit(24);
        },
        ::testing::ExitedWithCode(23), "");
    EXPECT_FALSE(fs::exists(checkout.path() / ".ulsp"));
    ASSERT_NO_THROW(cache::write_marker(checkout.path(), {}));
    EXPECT_TRUE(cache::read_marker(checkout.path()).marker.has_value());
}

TEST(EngineMarker, KeepsAnExistingReadOnlyMarkerDirectory) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root can publish into a read-only directory";
    }
    const TempDir checkout;
    const auto directory = checkout.path() / ".ulsp";
    const cache::Marker old{cache::marker_format, "1.2.3", "/cache", 1, true};
    cache::write_marker(checkout.path(), old);
    fs::permissions(directory, fs::perms::owner_read);

    EXPECT_THROW(cache::write_marker(checkout.path(), {}), cache::MarkerRefused);
    EXPECT_EQ(fs::status(directory).permissions() & fs::perms::all, fs::perms::owner_read);
    fs::permissions(directory, fs::perms::owner_all);
    EXPECT_EQ(cache::read_marker(checkout.path()).marker, old);
}

TEST(EngineMarker, FirstPublicationPreservesAConcurrentlyCreatedDirectory) {
    const TempDir checkout;
    fs::permissions(checkout.path(), fs::perms::owner_all);
    const auto directory = checkout.path() / ".ulsp";
    bool appeared = false;
    const cache::detail::MarkerHooks hooks{
        .next_temp_name = {},
        .staged = {},
        .preparing_directory =
            [&] {
                appeared = fs::create_directory(directory);
                fs::permissions(directory, fs::perms::owner_write | fs::perms::owner_exec);
            },
    };
    ASSERT_NO_THROW(cache::detail::write_marker_files(checkout.path(), "{}\n", hooks));
    EXPECT_TRUE(appeared);
    EXPECT_EQ(fs::status(directory).permissions() & fs::perms::all,
              fs::perms::owner_write | fs::perms::owner_exec);
    fs::permissions(directory, fs::perms::owner_all);
    EXPECT_TRUE(fs::is_regular_file(cache::marker_path(checkout.path())));
}

/// On NFS `ulsp init` ended with "cannot publish marker directory: Invalid argument".
TEST(EngineMarker, WhereEveryRenameMayReplaceTheDirectoryIsMadeInPlace) {
    for (const int error : {EINVAL, EOPNOTSUPP, ENOSYS}) {
        for (const bool appears : {false, true}) {
            SCOPED_TRACE(std::to_string(error) + (appears ? ", made by another meanwhile" : ""));
            const TempDir checkout;
            fs::permissions(checkout.path(), fs::perms::owner_all);
            const auto directory = checkout.path() / ".ulsp";
            const cache::detail::MarkerHooks hooks{
                .next_temp_name = {},
                .staged = {},
                .preparing_directory =
                    [&] {
                        if (appears) {
                            fs::create_directory(directory);
                            fs::permissions(directory,
                                            fs::perms::owner_write | fs::perms::owner_exec);
                        }
                    },
            };
            EXPECT_EXIT(
                {
                    if (!refuse_rename_flags(static_cast<unsigned>(error))) {
                        ::_exit(2);
                    }
                    ::umask(0177);
                    cache::detail::write_marker_files(checkout.path(), "{}\n", hooks);
                    ::_exit(0);
                },
                ::testing::ExitedWithCode(0), "");
            // Its owner's access is mended in the one made here, and another's left as it is.
            EXPECT_EQ(fs::status(directory).permissions() & fs::perms::all,
                      static_cast<fs::perms>(appears ? 0300U : 0700U));
            fs::permissions(directory, fs::perms::owner_all);
            EXPECT_TRUE(fs::is_regular_file(cache::marker_path(checkout.path())));
            EXPECT_EQ(std::distance(fs::directory_iterator(checkout.path()), {}), 1)
                << "nothing is left beside it";
        }
    }
}

/// An entry of an NFSv4 ACL, as the attribute `system.nfs4_acl` has it.
std::string entry(std::uint32_t type, std::uint32_t flags, std::uint32_t mask,
                  std::string_view who) {
    std::string out;
    for (const auto number : {type, flags, mask, static_cast<std::uint32_t>(who.size())}) {
        for (const unsigned shift : {24U, 16U, 8U, 0U}) {
            out += static_cast<char>(number >> shift & 0xFFU);
        }
    }
    out += who;
    out.resize((out.size() + 3) / 4 * 4, '\0');
    return out;
}

std::string acl_of(std::initializer_list<std::string> entries) {
    std::string out{'\0', '\0', '\0', static_cast<char>(entries.size())};
    for (const auto& one : entries) {
        out += one;
    }
    return out;
}

// No filesystem of a test machine is NFS. The numbers are what Linux 7.0 answers for directories of
// mode 0700, 0755 and 0775 on a mount of its own server.
TEST(EngineMarker, AnAclOfNfsSaysWhoElseMayWrite) {
    using cache::detail::marker_posix::only_owner_writes;
    constexpr std::uint32_t allow = 0;
    constexpr std::uint32_t deny = 1;
    const auto owner = entry(allow, 0, 0x1601e7, "OWNER@");
    const auto nobody = entry(allow, 0, 0x120080, "EVERYONE@");
    EXPECT_TRUE(only_owner_writes(acl_of({owner, entry(allow, 0, 0x120080, "GROUP@"), nobody})));
    const auto reads = entry(allow, 0, 0x1200a1, "GROUP@");
    EXPECT_TRUE(only_owner_writes(acl_of({owner, reads, entry(allow, 0, 0x1200a1, "EVERYONE@")})));
    EXPECT_FALSE(only_owner_writes(acl_of({owner, entry(allow, 0, 0x1200e7, "GROUP@"), nobody})));

    // What no mode shows: an account by its name, and one that new entries inherit.
    EXPECT_TRUE(only_owner_writes(acl_of({owner, entry(allow, 0, 0x1200a1, "eve@example.org")})));
    for (const std::uint32_t write : {0x2U, 0x4U, 0x40U, 0x10000U, 0x40000U, 0x80000U}) {
        SCOPED_TRACE(write);
        EXPECT_FALSE(only_owner_writes(acl_of({owner, entry(allow, 0, write, "eve@example.org")})));
        EXPECT_FALSE(only_owner_writes(acl_of({owner, entry(allow, 0xb, write, "GROUP@")})));
        EXPECT_TRUE(only_owner_writes(acl_of({owner, entry(deny, 0, write, "eve@example.org")})));
    }

    // One that cannot be read says nothing.
    const auto whole = acl_of({owner, nobody});
    for (std::size_t cut = 0; cut < whole.size(); ++cut) {
        EXPECT_FALSE(only_owner_writes(whole.substr(0, cut))) << cut;
    }
    EXPECT_FALSE(only_owner_writes(whole + "more"));
    EXPECT_FALSE(only_owner_writes(acl_of({})));
    EXPECT_FALSE(only_owner_writes(acl_of({owner, entry(9, 0, 0, "OWNER@")})));
}

TEST(EngineMarker, FirstPublicationInheritsSharedCheckoutModeAndGroup) {
    const TempDir parent;
    fs::permissions(parent.path(), fs::perms::owner_all);
    const auto checkout = parent.path() / "shared";
    fs::create_directory(checkout);
    fs::permissions(checkout, fs::perms::all | fs::perms::set_gid);
    const auto directory = checkout / ".ulsp";

    bool saw_private_stage = false;
    const cache::detail::MarkerHooks hooks{
        .next_temp_name = {},
        .staged = {},
        .preparing_directory =
            [&] {
                for (const auto& entry : fs::directory_iterator(parent.path())) {
                    if (entry.path() != checkout) {
                        EXPECT_EQ(entry.status().permissions() & fs::perms::all,
                                  fs::perms::owner_all);
                        saw_private_stage = true;
                    }
                }
            },
    };
    const auto previous = ::umask(0102);
    EXPECT_NO_THROW(cache::detail::write_marker_files(checkout, "{}\n", hooks));
    ::umask(previous);
    EXPECT_TRUE(saw_private_stage);

    struct stat root_info {};

    struct stat marker_info {};

    ASSERT_EQ(::stat(checkout.c_str(), &root_info), 0);
    ASSERT_EQ(::stat(directory.c_str(), &marker_info), 0);
    EXPECT_EQ(marker_info.st_gid, root_info.st_gid);
    EXPECT_EQ(marker_info.st_mode & 07777, 02775U);
    EXPECT_EQ(std::distance(fs::directory_iterator(parent.path()), fs::directory_iterator{}), 1);
    EXPECT_EQ(std::distance(fs::directory_iterator(checkout), fs::directory_iterator{}), 1);

    EXPECT_NO_THROW(cache::write_marker(checkout, {}));
    EXPECT_EQ(std::distance(fs::directory_iterator(checkout), fs::directory_iterator{}), 1);
    EXPECT_TRUE(cache::read_marker(checkout).marker.has_value());
}

TEST(EngineMarker, FirstPublicationCanUseThePrivateIndexCache) {
    const TempDir parent;
    fs::permissions(parent.path(), fs::perms::all);
    const auto checkout = parent.path() / "checkout";
    const auto index_cache = parent.path() / "cache";
    const auto scratch = parent.path() / "scratch";
    fs::create_directory(checkout);
    fs::create_directory(index_cache);
    fs::create_directory(scratch);
    fs::permissions(checkout, fs::perms::all);
    fs::permissions(index_cache, fs::perms::owner_all);
    fs::permissions(scratch, fs::perms::all);

    const cache::Marker marker{cache::marker_format, "1.2.3", index_cache.string(), 1, true};
    EXPECT_EXIT(
        {
            if (::setenv("TMPDIR", scratch.c_str(), 1) != 0) {
                ::_exit(24);
            }
            try {
                cache::write_marker(checkout, {});
                ::_exit(25);
            } catch (const cache::MarkerRefused&) { // the index is good without one
            }
            cache::write_marker(checkout, marker);
            ::_exit(0);
        },
        ::testing::ExitedWithCode(0), "");
    EXPECT_EQ(cache::read_marker(checkout).marker, marker);
    EXPECT_TRUE(fs::is_empty(index_cache));
    EXPECT_TRUE(fs::is_empty(scratch));
    EXPECT_EQ(std::distance(fs::directory_iterator(checkout), fs::directory_iterator{}), 1);
}

std::vector<gid_t> supplementary_groups() {
    const int count = ::getgroups(0, nullptr);
    if (count < 0) {
        throw core::IoError("marker test", "cannot count supplementary groups", "check getgroups");
    }
    std::vector<gid_t> groups(static_cast<std::size_t>(count));
    if (::getgroups(count, groups.data()) != count) {
        throw core::IoError("marker test", "cannot read supplementary groups", "check getgroups");
    }
    std::erase(groups, ::getegid());
    return groups;
}

TEST(EngineMarker, OffCheckoutPreparationInheritsADistinctSetgidCheckoutGroup) {
    const auto groups = supplementary_groups();
    if (groups.empty()) {
        GTEST_SKIP() << "the writer needs a supplementary group distinct from its effective group";
    }
    const auto group = groups.front();

    const TempDir parent;
    fs::permissions(parent.path(), fs::perms::owner_all);
    const auto checkout = parent.path() / "checkout";
    fs::create_directory(checkout);
    ASSERT_EQ(::chown(checkout.c_str(), static_cast<uid_t>(-1), group), 0);
    fs::permissions(checkout, fs::perms::all | fs::perms::set_gid);
    ASSERT_EQ(::mkdir((checkout / "native").c_str(), 0777), 0);

    const cache::detail::MarkerHooks hooks{
        .next_temp_name = {},
        .staged = {},
        .preparing_directory =
            [&] {
                for (const auto& entry : fs::directory_iterator(parent.path())) {
                    if (entry.path() != checkout) {
                        struct stat info {};
                        ASSERT_EQ(::stat(entry.path().c_str(), &info), 0);
                        EXPECT_EQ(info.st_gid, group);
                        return;
                    }
                }
                ADD_FAILURE() << "missing off-checkout preparation directory";
            },
    };
    ASSERT_NO_THROW(cache::detail::write_marker_files(checkout, "{}\n", hooks));

    struct stat expected {};

    struct stat actual {};

    ASSERT_EQ(::stat((checkout / "native").c_str(), &expected), 0);
    ASSERT_EQ(::stat((checkout / ".ulsp").c_str(), &actual), 0);
    EXPECT_EQ(actual.st_gid, expected.st_gid);
    EXPECT_EQ(actual.st_mode, expected.st_mode);
}

TEST(EngineMarker, LinuxFilesystemsWithIntrinsicWriterGroupPolicy) {
    using cache::detail::marker_posix::uses_vfs_directory_group;
    EXPECT_TRUE(uses_vfs_directory_group(BTRFS_SUPER_MAGIC));
    EXPECT_TRUE(uses_vfs_directory_group(F2FS_SUPER_MAGIC));
    EXPECT_TRUE(uses_vfs_directory_group(TMPFS_MAGIC));
    EXPECT_TRUE(uses_vfs_directory_group(RAMFS_MAGIC));
    EXPECT_FALSE(uses_vfs_directory_group(EXT4_SUPER_MAGIC));
    EXPECT_FALSE(uses_vfs_directory_group(XFS_SUPER_MAGIC));
    EXPECT_FALSE(uses_vfs_directory_group(OVERLAYFS_SUPER_MAGIC));
}

TEST(EngineMarker, WriterGroupMountKeepsTheNativeNonSetgidGroup) {
    const auto groups = supplementary_groups();
    if (groups.empty()) {
        GTEST_SKIP() << "the writer needs a supplementary group distinct from its effective group";
    }
    auto volume = fs::temp_directory_path();

    struct statfs filesystem {};

    if (::statfs(volume.c_str(), &filesystem) != 0 ||
        (filesystem.f_type != BTRFS_SUPER_MAGIC && filesystem.f_type != F2FS_SUPER_MAGIC)) {
        volume = "/dev/shm";
        if (::statfs(volume.c_str(), &filesystem) != 0 || filesystem.f_type != TMPFS_MAGIC ||
            ::access(volume.c_str(), W_OK | X_OK) != 0) {
            GTEST_SKIP() << "the fixture needs a writable Btrfs, F2FS, or tmpfs volume";
        }
    }

    const TempDir parent(volume);
    fs::permissions(parent.path(), fs::perms::owner_all);
    const auto checkout = parent.path() / "checkout";
    fs::create_directory(checkout);
    const auto group = groups.front();
    ASSERT_EQ(::chown(checkout.c_str(), static_cast<uid_t>(-1), group), 0);
    fs::permissions(checkout, fs::perms::all);
    const auto native = checkout / "native";
    ASSERT_EQ(::mkdir(native.c_str(), 0777), 0);

    struct stat expected {};

    ASSERT_EQ(::stat(native.c_str(), &expected), 0);
    ASSERT_NE(expected.st_gid, group);

    bool saw_preparation = false;
    const cache::detail::MarkerHooks hooks{
        .next_temp_name = {},
        .staged = {},
        .preparing_directory =
            [&] {
                for (const auto& entry : fs::directory_iterator(parent.path())) {
                    if (entry.path() != checkout) {
                        struct stat prepared {};
                        ASSERT_EQ(::stat(entry.path().c_str(), &prepared), 0);
                        EXPECT_EQ(prepared.st_gid, expected.st_gid);
                        saw_preparation = true;
                    }
                }
            },
    };
    ASSERT_NO_THROW(cache::detail::write_marker_files(checkout, "{}\n", hooks));
    EXPECT_TRUE(saw_preparation);

    struct stat actual {};

    ASSERT_EQ(::stat((checkout / ".ulsp").c_str(), &actual), 0);
    EXPECT_EQ(actual.st_gid, expected.st_gid);
    EXPECT_EQ(actual.st_mode, expected.st_mode);
}

TEST(EngineMarker, FirstPublicationWithReadableCheckoutDoesNotRequireProcfs) {
    if (::geteuid() != 0) {
        GTEST_SKIP() << "run this chroot test as root in an isolated user namespace";
    }
    const TempDir sandbox;
    fs::permissions(sandbox.path(), fs::perms::owner_all);
    const auto checkout = sandbox.path() / "checkout";
    fs::create_directory(checkout);
    fs::permissions(checkout, fs::perms::all);

    bool capability_denied = false;
    const auto published_or_denied = [&](int status) {
        capability_denied = ::testing::ExitedWithCode(77)(status);
        return capability_denied || ::testing::ExitedWithCode(0)(status);
    };
    EXPECT_EXIT(
        {
            if (::chroot(sandbox.path().c_str()) != 0) {
                ::_exit(errno == EPERM ? 77 : 24);
            }
            if (::chdir("/") != 0) {
                ::_exit(24);
            }
            cache::write_marker("/checkout", {});
            ::_exit(0);
        },
        published_or_denied, "");
    if (capability_denied) {
        GTEST_SKIP() << "the process lacks chroot capability";
    }
    EXPECT_TRUE(cache::read_marker(checkout).marker.has_value());
}

TEST(EngineMarker, RecreatedMarkerInheritsTheCurrentSharedCheckoutPolicy) {
    const TempDir checkout;
    fs::permissions(checkout.path(), fs::perms::all);
    ASSERT_NO_THROW(cache::write_marker(checkout.path(), {}));
    const auto directory = checkout.path() / ".ulsp";
    fs::remove_all(directory);
    fs::permissions(checkout.path(), fs::perms::all | fs::perms::set_gid);

    // Linux POSIX ACL xattr version 2. The default grants rwx to owner,
    // r-x to group, and no permissions to other.
    constexpr unsigned char acl[]{
        2, 0, 0,   0,   1,   0,   7,  0, 255, 255, 255, 255, 4,   0,
        5, 0, 255, 255, 255, 255, 32, 0, 0,   0,   255, 255, 255, 255,
    };
    const int changed =
        ::setxattr(checkout.path().c_str(), "system.posix_acl_default", acl, sizeof(acl), 0);
    if (changed != 0 && errno == ENOTSUP) {
        GTEST_SKIP() << "the checkout filesystem does not support POSIX ACLs";
    }
    ASSERT_EQ(changed, 0);
    const auto native = checkout.path() / "native";
    ASSERT_EQ(::mkdir(native.c_str(), 0777), 0);

    ASSERT_NO_THROW(cache::write_marker(checkout.path(), {}));

    struct stat expected {};

    struct stat actual {};

    ASSERT_EQ(::stat(native.c_str(), &expected), 0);
    ASSERT_EQ(::stat(directory.c_str(), &actual), 0);
    EXPECT_EQ(actual.st_mode, expected.st_mode);
    EXPECT_EQ(actual.st_gid, expected.st_gid);
    unsigned char inherited[sizeof(acl)]{};
    EXPECT_EQ(
        ::getxattr(directory.c_str(), "system.posix_acl_default", inherited, sizeof(inherited)),
        sizeof(acl));
    EXPECT_TRUE(std::equal(std::begin(inherited), std::end(inherited), std::begin(acl)));
}

} // namespace
} // namespace ulsp::test
#endif
