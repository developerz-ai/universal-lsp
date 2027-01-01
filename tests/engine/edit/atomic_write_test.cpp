// edit::atomic_write replaces a user's source file: whole, with its access
// rules, or not at all. Each failure leaves the original as it was and no
// temporary file beside it.
#include "../core/temp_dir.hpp"
#include "../core/umask.hpp"
#include "edit/staged_file_posix.hpp"
#include "edit_files.hpp"
#include "engine/core/error.hpp"
#include "engine/edit/text_edit.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <csignal>
#include <initializer_list>
#endif
#if defined(__linux__)
#include <fcntl.h>
#include <sys/xattr.h>

#include <cerrno>
#include <cstdint>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::test::entries;
using ulsp::test::slurp;
using ulsp::test::TempDir;

TEST(EngineAtomicWrite, CreatesAndReplacesLeavingNoTemporaryFile) {
    const TempDir dir;
    const auto file = dir.path() / "a.ts";
    ulsp::edit::atomic_write(file, "one");
    EXPECT_EQ(slurp(file), "one");
    ulsp::edit::atomic_write(file, "two");
    EXPECT_EQ(slurp(file), "two");
    EXPECT_EQ(entries(dir), 1);
}

TEST(EngineAtomicWrite, AFailedReplaceRemovesTheTemporaryFile) {
    const TempDir dir;
    const auto target = dir.path() / "a.ts";
    fs::create_directory(target);
    EXPECT_THROW(ulsp::edit::atomic_write(target, "text"), ulsp::core::IoError);
    EXPECT_TRUE(fs::is_directory(target));
    EXPECT_EQ(entries(dir), 1);
}

#if !defined(_WIN32)
TEST(EngineAtomicWrite, KeepsTheModeOfTheFileItReplaces) {
    const TempDir dir;
    for (const mode_t mode : std::initializer_list<mode_t>{0600, 0640, 0444, 0755, 06755}) {
        const auto file = dir.write("run.py", "old");
        ASSERT_EQ(::chmod(file.c_str(), mode), 0);
        ulsp::edit::atomic_write(file, "new");

        struct stat after {};

        ASSERT_EQ(::stat(file.c_str(), &after), 0);
        EXPECT_EQ(after.st_mode & 07777U, mode);
        EXPECT_EQ(slurp(file), "new");
        fs::remove(file);
    }
}

// The walker never indexes a symlink; a file that became one since is replaced
// by a regular file with the target's mode, and the target is not written.
TEST(EngineAtomicWrite, ReplacesASymlinkAndNotItsTarget) {
    const TempDir dir;
    const auto target = dir.write("target.py", "target");
    ASSERT_EQ(::chmod(target.c_str(), 0750), 0);
    const auto link = dir.path() / "link.py";
    fs::create_symlink("target.py", link);
    ulsp::edit::atomic_write(link, "new");
    EXPECT_EQ(fs::symlink_status(link).type(), fs::file_type::regular);
    EXPECT_EQ(fs::status(link).permissions(), fs::perms{0750});
    EXPECT_EQ(slurp(link), "new");
    EXPECT_EQ(slurp(target), "target");
}

// What a write that outgrows RLIMIT_FSIZE sees: the kernel raises SIGXFSZ in
// the writing thread, while the temporary file is open and half written.
// That file is the first regular one among the descriptors opened since.
volatile std::sig_atomic_t first_free_descriptor = -1;
volatile std::sig_atomic_t staged_mode = -1;

void record_staged_mode(int) {
    const int first = first_free_descriptor;
    for (int fd = first; fd < first + 16; ++fd) {
        struct stat seen {};

        if (::fstat(fd, &seen) == 0 && S_ISREG(seen.st_mode)) {
            staged_mode = static_cast<std::sig_atomic_t>(seen.st_mode & 07777U);
            return;
        }
    }
}

TEST(EngineAtomicWrite, AFullDiskLeavesTheOriginalAndTheStagedTextWasNeverMoreReadable) {
    const TempDir dir;
    const auto file = dir.write("secret.py", "old");
    ASSERT_EQ(::chmod(file.c_str(), 0600), 0);

    struct sigaction action {};

    struct sigaction previous {};

    action.sa_handler = record_staged_mode;
    const int free = ::dup(0);
    ASSERT_GE(free, 0);
    first_free_descriptor = free;
    ::close(free);
    rlimit before{};
    ASSERT_EQ(::getrlimit(RLIMIT_FSIZE, &before), 0);
    ASSERT_EQ(::sigaction(SIGXFSZ, &action, &previous), 0);
    const rlimit small{4096, before.rlim_max};
    ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &small), 0);
    std::string problem;
    try {
        ulsp::edit::atomic_write(file, std::string(1U << 20U, 'x'));
    } catch (const ulsp::core::IoError& e) {
        problem = e.what();
    }
    ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &before), 0);
    ASSERT_EQ(::sigaction(SIGXFSZ, &previous, nullptr), 0);

    EXPECT_NE(problem.find("secret.py"), std::string::npos) << problem;
    EXPECT_EQ(staged_mode, 0600);
    EXPECT_EQ(slurp(file), "old");
    EXPECT_EQ(entries(dir), 1);
}

// A leftover of a crashed writer, or a link somebody planted under a name they
// guessed: neither is written through, nor deleted, nor in the way.
TEST(EngineAtomicWrite, ATakenStagingNameIsLeftAloneAndAnotherTried) {
    const TempDir dir;
    const auto victim = dir.path() / "victim";
    fs::create_directory(victim);
    fs::create_directory(dir.path() / "leftover");
    dir.write("leftover/a.py", "crashed");
    fs::create_directory_symlink(victim, dir.path() / "planted");
    std::vector<std::string> names{"leftover", "planted", "free"};
    {
        const ulsp::edit::detail::StagingDir staging({}, dir.path(), [&] {
            const std::string name = names.front();
            names.erase(names.begin());
            return name;
        });
        EXPECT_EQ(staging.path(), dir.path() / "free");
        EXPECT_EQ(fs::status(staging.path()).permissions(), fs::perms::owner_all);
    }
    EXPECT_FALSE(fs::exists(dir.path() / "free"));
    EXPECT_EQ(slurp(dir.path() / "leftover/a.py"), "crashed");
    EXPECT_TRUE(fs::is_symlink(dir.path() / "planted"));
    EXPECT_TRUE(fs::is_empty(victim));
    EXPECT_THROW(ulsp::edit::detail::StagingDir({}, dir.path(), [] { return "planted"; }),
                 ulsp::core::IoError);
}

#if defined(__linux__)
constexpr const char* access_acl = "system.posix_acl_access";

// The system can say yes and keep less, as chmod does with the set-group-id bit
// of a group the caller is not in. Here: a list that says no more than a mode.
TEST(EngineAtomicWrite, AccessRulesTheSystemKeptOnlyInPartAreRefused) {
    const TempDir dir;
    const auto path = dir.write("a.py", "old");
    const ulsp::core::UniqueFd file(::open(path.c_str(), O_RDWR | O_CLOEXEC));
    ASSERT_EQ(::fchmod(file.get(), 0644), 0); // what the list below says
    auto access = ulsp::edit::detail::FileAccess::read(file.get());
    ASSERT_TRUE(access);
    EXPECT_TRUE(access->give(file.get()));
    const std::array<std::uint32_t, 7> list{2,          0x00060001, 0xffffffff, 0x00040004,
                                            0xffffffff, 0x00040020, 0xffffffff};
    if (::fsetxattr(file.get(), access_acl, list.data(), sizeof(list), 0) != 0) {
        ASSERT_EQ(errno, ENOTSUP);
        GTEST_SKIP() << "the temp filesystem has no POSIX ACLs";
    }
    ASSERT_EQ(::fgetxattr(file.get(), access_acl, nullptr, 0), -1);
    ASSERT_EQ(errno, ENODATA) << "the kernel turns such a list into a mode";
    EXPECT_EQ(ulsp::edit::detail::FileAccess::read(file.get()), access);
    access->acl.assign(reinterpret_cast<const char*>(list.data()), sizeof(list));
    EXPECT_FALSE(access->give(file.get()));
}
#endif

// A umask that takes every right makes a file nobody can open by its name:
// the text goes through the descriptor that created it.
TEST(EngineAtomicWrite, WritesThroughTheDescriptorThatCreatedTheFile) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root opens any file";
    }
    const TempDir dir;
    const auto file = dir.write("a.py", "old");
    ASSERT_EQ(::chmod(file.c_str(), 0640), 0);
    {
        const ulsp::test::UmaskScope nothing(0777);
        ulsp::edit::atomic_write(file, "new");
    }
    EXPECT_EQ(slurp(file), "new");
    EXPECT_EQ(fs::status(file).permissions(), fs::perms{0640});
}
#endif

#if defined(__linux__)
/// An ACL as the kernel stores it in its extended attribute.
struct AclEntry {
    std::uint16_t tag;
    std::uint16_t permissions;
    std::uint32_t id;
};

struct Acl {
    std::uint32_t version;
    std::array<AclEntry, 5> entries;
};

constexpr const char* default_acl = "system.posix_acl_default";

/// `user::rw-, user:<id>:rw-, group::---, mask::rw-, other::---`.
Acl acl_for(std::uint32_t user) {
    constexpr std::uint32_t no_id = 0xffffffff;
    static_assert(sizeof(Acl) == 44);
    return {2,
            {{{0x01, 6, no_id},
              {0x02, 6, user},
              {0x04, 0, no_id},
              {0x10, 6, no_id},
              {0x20, 0, no_id}}}};
}

/// False when the filesystem keeps no ACLs.
bool set_acl(const fs::path& path, const char* name, const Acl& acl) {
    if (::setxattr(path.c_str(), name, &acl, sizeof(acl), 0) == 0) {
        return true;
    }
    EXPECT_EQ(errno, ENOTSUP);
    return false;
}

/// The mode and the ACL's bytes ("" without one).
std::pair<mode_t, std::string> access_of(const fs::path& path) {
    struct stat info {};

    EXPECT_EQ(::stat(path.c_str(), &info), 0);
    std::string acl(256, '\0');
    const auto size = ::getxattr(path.c_str(), access_acl, acl.data(), acl.size());
    acl.resize(size < 0 ? 0 : static_cast<std::size_t>(size));
    return {info.st_mode, acl};
}

// The mode of a file with an ACL shows the ACL's mask as its group bits, so
// copying the mode alone would give the owning group what one named user had.
// A default ACL on the directory gives every new file, the staged one too,
// rules that the original may not have.
TEST(EngineAtomicWrite, ReproducesTheAccessRulesInADirectoryWithADefaultAcl) {
    const TempDir dir;
    const auto plain = dir.write("plain.py", "old"); // made before the default ACL
    ASSERT_EQ(::chmod(plain.c_str(), 0664), 0);
    if (!set_acl(dir.path(), default_acl, acl_for(12345))) {
        GTEST_SKIP() << "the temp filesystem has no POSIX ACLs";
    }
    const auto inherited = dir.write("inherited.py", "old");
    const auto own = dir.write("own.py", "old");
    ASSERT_TRUE(set_acl(own, access_acl, acl_for(54321)));
    ASSERT_EQ(access_of(plain).second, "");
    ASSERT_NE(access_of(inherited).second, "");
    ASSERT_NE(access_of(inherited).second, access_of(own).second);
    for (const auto& file : {plain, inherited, own}) {
        const auto before = access_of(file);
        ulsp::edit::atomic_write(file, "new");
        EXPECT_EQ(slurp(file), "new");
        EXPECT_EQ(access_of(file), before) << file;
    }
    EXPECT_EQ(entries(dir), 3);
}
#endif

} // namespace
