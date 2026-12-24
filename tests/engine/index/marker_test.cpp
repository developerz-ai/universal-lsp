#include "../core/temp_dir.hpp"
#include "cache/marker_files.hpp"
#include "engine/cache/marker.hpp"

#include <gtest/gtest.h>

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if defined(__APPLE__)
#include <membership.h>
#include <sys/acl.h>
#endif

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

std::string read_all(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

void write_all(const fs::path& p, const std::string& s) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << s;
}

TEST(EngineMarker, RoundTripsAndIgnoresItself) {
    const TempDir dir;
    EXPECT_FALSE(cache::usable(cache::read_marker(dir.path())));
    EXPECT_NE(cache::read_marker(dir.path()).problem.find("ulsp init"), std::string::npos);
    const cache::Marker m{cache::marker_format, "1.2.3", "/c", 9, true};
    cache::write_marker(dir.path(), m);
    const auto read = cache::read_marker(dir.path());
    ASSERT_TRUE(read.marker.has_value());
    EXPECT_EQ(read.marker, std::optional<cache::Marker>(m));
    EXPECT_TRUE(cache::usable(read));
    EXPECT_EQ(read_all(dir.path() / ".ulsp" / ".gitignore"), "*\n");
    write_all(cache::marker_path(dir.path()), "{\"format\":1,\"engine_version\":\"1\","
                                              "\"cache_dir\":\"/c\",\"epoch\":1,\"complete\":false,"
                                              "\"future_field\":[1]}");
    const auto incomplete = cache::read_marker(dir.path());
    ASSERT_TRUE(incomplete.marker.has_value()); // unknown fields are ignored
    EXPECT_FALSE(cache::usable(incomplete));
    write_all(cache::marker_path(dir.path()), "{not json");
    EXPECT_FALSE(cache::read_marker(dir.path()).marker.has_value());
}

TEST(EngineMarker, SaysWhenItSpeaksOfAnotherVersionsCache) {
    const cache::Marker m{cache::marker_format, "0.7.0", "/c/old", 9, true};
    EXPECT_EQ(cache::other_writer(m, "/c/old"), "");
    EXPECT_EQ(cache::other_writer(m, "/c/new"), ", written by ulsp 0.7.0 for the cache /c/old");
}

TEST(EngineMarker, RefusesALinkedMarkerDirectory) {
    const TempDir checkout;
    const TempDir unrelated;
    std::error_code error;
    fs::create_directory_symlink(unrelated.path(), checkout.path() / ".ulsp", error);
    if (error) {
        GTEST_SKIP() << "directory symlinks unavailable: " << error.message();
    }

    EXPECT_THROW(cache::write_marker(checkout.path(), {}), core::IoError);
    EXPECT_TRUE(fs::is_empty(unrelated.path()));
}

TEST(EngineMarker, RetriesAnOccupiedTemporaryNameAndReplacesOnRestart) {
    const TempDir checkout;
    const fs::path directory = checkout.path() / ".ulsp";
    const fs::path occupied = directory / "occupied.tmp";
    fs::create_directory(directory);
    fs::permissions(directory, fs::perms::owner_all);
    write_all(occupied, "keep");

    int attempts = 0;
    const cache::detail::MarkerHooks hooks{
        .next_temp_name =
            [&] {
                ++attempts;
                return attempts == 1 ? occupied.filename().string()
                                     : "attempt-" + std::to_string(attempts) + ".tmp";
            },
        .staged = {},
    };
    cache::detail::write_marker_files(checkout.path(), "{}\n", hooks);
    EXPECT_EQ(attempts, 3);
    EXPECT_EQ(read_all(occupied), "keep");
    EXPECT_EQ(read_all(directory / ".gitignore"), "*\n");
    EXPECT_EQ(read_all(cache::marker_path(checkout.path())), "{}\n");

    const cache::Marker marker{cache::marker_format, "1.2.3", "/cache", 2, true};
    cache::write_marker(checkout.path(), marker);
    EXPECT_EQ(cache::read_marker(checkout.path()).marker, marker);
    EXPECT_EQ(read_all(occupied), "keep");
}

#if defined(O_PATH) || defined(O_SEARCH)
TEST(EngineMarker, UpdatesAnExistingMarkerInATraversableCheckout) {
    const TempDir checkout;
    const auto directory = checkout.path() / ".ulsp";
    fs::create_directory(directory);
    fs::permissions(directory, fs::perms::owner_all);
    fs::permissions(checkout.path(), fs::perms::owner_exec);

    const cache::Marker marker{cache::marker_format, "1.2.3", "/cache", 1, true};
    EXPECT_NO_THROW(cache::write_marker(checkout.path(), marker));
    EXPECT_EQ(cache::read_marker(checkout.path()).marker, marker);

    fs::permissions(checkout.path(), fs::perms::owner_all);
}

TEST(EngineMarker, UpdatesAMarkerDirectoryWithWriteAndSearchAccess) {
    const TempDir checkout;
    const auto directory = checkout.path() / ".ulsp";
    fs::create_directory(directory);
    fs::permissions(directory, fs::perms::owner_write | fs::perms::owner_exec);

    const cache::Marker marker{cache::marker_format, "1.2.3", "/cache", 1, true};
    EXPECT_NO_THROW(cache::write_marker(checkout.path(), marker));
    EXPECT_EQ(cache::read_marker(checkout.path()).marker, marker);

    fs::permissions(directory, fs::perms::owner_all);
}
#endif

#if !defined(_WIN32)
class TempEnvironment {
public:
    explicit TempEnvironment(const fs::path& scratch) {
        const char* current = std::getenv("TMPDIR");
        if (current != nullptr) {
            previous_ = current;
        }
        EXPECT_EQ(::setenv("TMPDIR", scratch.c_str(), 1), 0);
    }

    ~TempEnvironment() {
        if (previous_) {
            (void)::setenv("TMPDIR", previous_->c_str(), 1);
        } else {
            (void)::unsetenv("TMPDIR");
        }
    }

    TempEnvironment(const TempEnvironment&) = delete;
    TempEnvironment& operator=(const TempEnvironment&) = delete;

private:
    std::optional<std::string> previous_;
};

std::vector<fs::path> observed_staging(const fs::path& checkout) {
    std::vector<fs::path> paths;
    cache::detail::write_marker_files(checkout, "{}\n",
                                      {
                                          .next_temp_name = {},
                                          .staged =
                                              [&](const fs::path& file) {
                                                  EXPECT_TRUE(fs::is_regular_file(file));
                                                  paths.push_back(file);
                                              },
                                      });
    for (const auto& file : paths) {
        EXPECT_FALSE(fs::exists(file));
    }
    return paths;
}

TEST(EngineMarker, CreatesAGroupWritableNonStickyDestination) {
    const TempDir checkout;
    const auto previous = ::umask(0002);
    EXPECT_NO_THROW(cache::write_marker(checkout.path(), {}));
    ::umask(previous);

    const auto mode = fs::status(checkout.path() / ".ulsp").permissions();
    EXPECT_EQ(mode & fs::perms::sticky_bit, fs::perms::none);
    EXPECT_NE(mode & fs::perms::group_write, fs::perms::none);
}

TEST(EngineMarker, StagesInTheProtectedCheckoutForASharedMarkerDirectory) {
    const TempDir checkout;
    const auto directory = checkout.path() / ".ulsp";
    fs::create_directory(directory);
    fs::permissions(checkout.path(), fs::perms::owner_all);
    fs::permissions(directory, fs::perms::all);

    const auto paths = observed_staging(checkout.path());
    ASSERT_EQ(paths.size(), 2U);
    for (const auto& file : paths) {
        EXPECT_EQ(file.parent_path(), checkout.path());
    }
}

TEST(EngineMarker, TriesProtectedScratchWhenTheCheckoutIsReadOnly) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root can write the read-only fixture";
    }
    const TempDir checkout;
    const TempDir scratch;
    const TempEnvironment use_scratch(scratch.path());
    fs::permissions(scratch.path(), fs::perms::owner_all);
    const auto directory = checkout.path() / ".ulsp";
    fs::create_directory(directory);
    fs::permissions(directory, fs::perms::all);
    fs::permissions(checkout.path(), fs::perms::owner_read | fs::perms::owner_exec);

    std::vector<fs::path> paths;
    EXPECT_NO_THROW(paths = observed_staging(checkout.path()));
    fs::permissions(checkout.path(), fs::perms::owner_all);
    ASSERT_EQ(paths.size(), 2U);
    for (const auto& file : paths) {
        EXPECT_EQ(file.parent_path(), scratch.path());
    }
}

TEST(EngineMarker, RetriesAnotherStagingParentAfterCrossDeviceRename) {
    const TempDir checkout;
    const TempDir scratch;
    const TempEnvironment use_scratch(scratch.path());
    const auto directory = checkout.path() / ".ulsp";
    fs::create_directory(directory);
    fs::permissions(checkout.path(), fs::perms::owner_all);
    fs::permissions(scratch.path(), fs::perms::owner_all);
    fs::permissions(directory, fs::perms::all);

    std::vector<fs::path> staged;
    int attempts = 0;
    cache::detail::write_marker_files(
        checkout.path(), "{}\n",
        {
            .next_temp_name = {},
            .staged = [&](const fs::path& file) { staged.push_back(file); },
            .rename =
                [&](int from, const char* source, int to, const char* destination) {
                    if (++attempts == 1) {
                        errno = EXDEV;
                        return -1;
                    }
                    return ::renameat(from, source, to, destination);
                },
        });
    ASSERT_EQ(staged.size(), 3U);
    EXPECT_EQ(attempts, 3);
    EXPECT_EQ(staged[0].parent_path(), checkout.path());
    EXPECT_EQ(staged[1].parent_path(), scratch.path());
    EXPECT_EQ(staged[2].parent_path(), scratch.path());
    for (const auto& path : staged) {
        EXPECT_FALSE(fs::exists(path));
    }
    EXPECT_EQ(read_all(directory / ".gitignore"), "*\n");
    EXPECT_EQ(read_all(cache::marker_path(checkout.path())), "{}\n");
}

#if defined(__APPLE__)
bool set_inheritable_read_acl(const fs::path& path, const uuid_t principal) {
    acl_t acl = ::acl_init(1);
    if (acl == nullptr) {
        return false;
    }
    acl_entry_t entry{};
    acl_permset_t permissions{};
    acl_flagset_t flags{};
    const bool created = ::acl_create_entry(&acl, &entry) == 0 &&
                         ::acl_set_tag_type(entry, ACL_EXTENDED_ALLOW) == 0 &&
                         ::acl_set_qualifier(entry, principal) == 0 &&
                         ::acl_get_permset(entry, &permissions) == 0 &&
                         ::acl_add_perm(permissions, ACL_READ_DATA) == 0 &&
                         ::acl_get_flagset_np(entry, &flags) == 0 &&
                         ::acl_add_flag_np(flags, ACL_ENTRY_FILE_INHERIT) == 0 &&
                         ::acl_add_flag_np(flags, ACL_ENTRY_DIRECTORY_INHERIT) == 0 &&
                         ::acl_set_file(path.c_str(), ACL_TYPE_EXTENDED, acl) == 0;
    ::acl_free(acl);
    return created;
}

TEST(EngineMarker, SkipsAnInheritableAclThatGrantsAccessToAnotherPrincipal) {
    const TempDir checkout;
    const TempDir scratch;
    const TempEnvironment use_scratch(scratch.path());
    const auto directory = checkout.path() / ".ulsp";
    fs::create_directory(directory);
    fs::permissions(checkout.path(), fs::perms::owner_all);
    fs::permissions(scratch.path(), fs::perms::owner_all);
    fs::permissions(directory, fs::perms::all);

    uuid_t group{};
    ASSERT_EQ(::mbr_gid_to_uuid(::getegid(), group), 0);
    ASSERT_TRUE(set_inheritable_read_acl(checkout.path(), group));
    const auto paths = observed_staging(checkout.path());
    ASSERT_EQ(paths.size(), 2U);
    for (const auto& file : paths) {
        EXPECT_EQ(file.parent_path(), scratch.path());
    }
}

TEST(EngineMarker, UsesPrivateFallbackWithAnInheritedOwnerOnlyAcl) {
    const TempDir checkout;
    const TempDir scratch;
    const TempEnvironment use_scratch(scratch.path());
    const auto directory = checkout.path() / ".ulsp";
    fs::create_directory(directory);
    fs::permissions(checkout.path(), fs::perms::all);
    fs::permissions(scratch.path(), fs::perms::all);
    fs::permissions(directory, fs::perms::all);

    uuid_t owner{};
    ASSERT_EQ(::mbr_uid_to_uuid(::geteuid(), owner), 0);
    ASSERT_TRUE(set_inheritable_read_acl(directory, owner));
    const auto paths = observed_staging(checkout.path());
    ASSERT_EQ(paths.size(), 2U);
    const auto staging = paths[0].parent_path();
    EXPECT_EQ(staging.parent_path(), directory);
    auto acl = ::acl_get_file(staging.c_str(), ACL_TYPE_EXTENDED);
    ASSERT_NE(acl, nullptr);
    acl_entry_t entry{};
    EXPECT_EQ(::acl_get_entry(acl, ACL_FIRST_ENTRY, &entry), 0);
    ::acl_free(acl);
}
#endif

#if defined(O_PATH) || defined(O_SEARCH)
TEST(EngineMarker, KeepsMarkerReadableWhenUmaskRemovesOwnerAccess) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root can read the restrictive fixture";
    }
    for (const unsigned mask : {
             0400U, 0177U,
#if defined(O_PATH)
             0777U, // elsewhere: RefusesADirectoryTheUmaskClosedToItsOwner
#endif
         }) {
        const TempDir checkout;
        const TempDir scratch;
        const TempEnvironment use_scratch(scratch.path());
        const auto directory = checkout.path() / ".ulsp";
        fs::create_directory(directory);
        fs::permissions(checkout.path(), fs::perms::all);
        fs::permissions(directory, fs::perms::all);
        fs::permissions(scratch.path(), fs::perms::all);

        std::vector<fs::path> paths;
        const auto previous = ::umask(static_cast<mode_t>(mask));
        EXPECT_NO_THROW(paths = observed_staging(checkout.path()));
        const auto kept = ::umask(previous);
        EXPECT_EQ(kept, mask);
        ASSERT_EQ(paths.size(), 2U) << mask;
        EXPECT_EQ(paths[0].parent_path().parent_path(), directory);
        EXPECT_EQ(fs::status(paths[0].parent_path()).permissions() & fs::perms::all,
                  fs::perms::owner_all);
        EXPECT_EQ(read_all(directory / ".gitignore"), "*\n");
        EXPECT_EQ(read_all(cache::marker_path(checkout.path())), "{}\n");
    }
}
#endif

#if defined(__linux__)
TEST(EngineMarker, StagesInAPrivateSameVolumeDirectoryWhenScratchIsElsewhere) {
    const TempDir checkout;

    struct stat target {};

    struct stat scratch {};

    ASSERT_EQ(::stat(checkout.path().c_str(), &target), 0);
    if (::stat("/dev/shm", &scratch) != 0 || scratch.st_dev == target.st_dev) {
        GTEST_SKIP() << "the test needs /dev/shm on a different filesystem";
    }
    const TempEnvironment use_scratch("/dev/shm");
    const auto directory = checkout.path() / ".ulsp";
    fs::create_directory(directory);
    fs::permissions(checkout.path(), fs::perms::all);
    fs::permissions(directory, fs::perms::all);

    std::vector<fs::path> paths;
    const auto previous = ::umask(0177);
    EXPECT_NO_THROW(paths = observed_staging(checkout.path()));
    const auto kept = ::umask(previous);
    EXPECT_EQ(kept, 0177);
    ASSERT_EQ(paths.size(), 2U);
    const auto staging = paths[0].parent_path();
    EXPECT_EQ(staging.parent_path(), directory);
    EXPECT_EQ(paths[1].parent_path(), staging);
    EXPECT_EQ(fs::status(staging).permissions() & fs::perms::all, fs::perms::owner_all);
    EXPECT_TRUE(fs::is_empty(staging));
    const auto next = observed_staging(checkout.path());
    ASSERT_EQ(next.size(), 2U);
    EXPECT_EQ(next[0].parent_path(), staging);
    EXPECT_EQ(next[1].parent_path(), staging);
    EXPECT_TRUE(fs::is_empty(staging));
    EXPECT_EQ(fs::status(directory).permissions() & fs::perms::all, fs::perms::all);
    fs::permissions(checkout.path(), fs::perms::owner_all);
}
#endif

TEST(EngineMarker, GitIgnoreIsReadableInASharedMarkerDirectory) {
    const TempDir checkout;
    const auto directory = checkout.path() / ".ulsp";
    fs::create_directory(directory);
    fs::permissions(directory, fs::perms::all);
    ASSERT_NO_THROW(cache::write_marker(checkout.path(), {}));
    EXPECT_EQ(fs::status(directory / ".gitignore").permissions() & fs::perms::all,
              fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read |
                  fs::perms::others_read);
    EXPECT_EQ(fs::status(cache::marker_path(checkout.path())).permissions() & fs::perms::all,
              fs::perms::owner_read | fs::perms::owner_write);
}

#if defined(O_PATH) || defined(O_SEARCH)
TEST(EngineMarker, FirstPublicationRepairsOwnerSearchWithoutWideningTheUmask) {
    // What the umask leaves the others stays theirs; the owner gets everything.
    for (const unsigned mask : {
             0177U, 0122U,
#if defined(O_PATH)
             0777U, // elsewhere: RefusesADirectoryTheUmaskClosedToItsOwner
#endif
         }) {
        const TempDir checkout;
        const auto previous = ::umask(static_cast<mode_t>(mask));
        EXPECT_NO_THROW(cache::write_marker(checkout.path(), {}));
        const auto kept = ::umask(previous);
        EXPECT_EQ(kept, mask);
        EXPECT_TRUE(cache::read_marker(checkout.path()).marker.has_value());
        EXPECT_EQ(fs::status(checkout.path() / ".ulsp").permissions() & fs::perms::all,
                  static_cast<fs::perms>((0777U & ~mask) | 0700U))
            << mask;
    }
}
#endif

TEST(EngineMarker, StagesInsideAnExistingDirectoryWithARestrictiveUmask) {
    const TempDir checkout;
    fs::create_directory(checkout.path() / ".ulsp");
    const auto previous = ::umask(0177);
    EXPECT_NO_THROW(cache::write_marker(checkout.path(), {}));
    ::umask(previous);
    EXPECT_TRUE(cache::read_marker(checkout.path()).marker.has_value());
}
#endif

TEST(EngineMarker, RemovesItsTemporaryFileOnPublishFailure) {
    const TempDir checkout;
    const fs::path marker = cache::marker_path(checkout.path());
    fs::create_directories(marker);
    fs::permissions(marker.parent_path(), fs::perms::owner_all);
    EXPECT_THROW(cache::write_marker(checkout.path(), {}), core::IoError);
    for (const auto& entry : fs::directory_iterator(marker.parent_path())) {
        EXPECT_NE(entry.path().extension(), ".tmp");
    }

    ASSERT_TRUE(fs::remove(marker));
    cache::write_marker(checkout.path(), {});
    EXPECT_TRUE(cache::read_marker(checkout.path()).marker.has_value());
}

} // namespace
} // namespace ulsp::test
