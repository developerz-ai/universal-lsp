// edit::atomic_write replaces a user's source file: whole, with its access
// rules, or not at all. Each failure leaves the original as it was and no
// temporary file beside it.
#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/edit/text_edit.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <csignal>
#endif
#if defined(__linux__)
#include <sys/xattr.h>

#include <cerrno>
#include <cstdint>
#include <utility>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::test::TempDir;

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::ptrdiff_t entries(const TempDir& dir) {
    return std::distance(fs::directory_iterator(dir.path()), fs::directory_iterator());
}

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

/// Three files holding "old" to be given "new".
std::vector<ulsp::edit::Replacement> three_files(const TempDir& dir) {
    std::vector<ulsp::edit::Replacement> files;
    for (const char* name : {"a.ts", "b.ts", "c.ts"}) {
        files.push_back({dir.write(name, "old"), "old", "new"});
    }
    return files;
}

TEST(EngineReplaceFiles, WritesThemAll) {
    const TempDir dir;
    const auto files = three_files(dir);
    const auto out = ulsp::edit::replace_files(files);
    EXPECT_TRUE(out.blocked.empty());
    EXPECT_FALSE(out.failed);
    EXPECT_EQ(out.written, 3U);
    for (const auto& f : files) {
        EXPECT_EQ(slurp(f.path), "new");
    }
    EXPECT_EQ(entries(dir), 3);
}

TEST(EngineReplaceFiles, EveryFileThatCannotBeReplacedIsNamedAndNoneIsWritten) {
    const TempDir dir;
    const auto files = three_files(dir);
    std::ofstream(files[0].path) << "saved by an editor";
    fs::remove(files[2].path);
    fs::create_directory(files[2].path);
    const auto out = ulsp::edit::replace_files(files);
    ASSERT_EQ(out.blocked.size(), 2U);
    EXPECT_EQ(out.blocked[0].file, 2U);
    EXPECT_FALSE(out.blocked[0].drifted);
    EXPECT_EQ(out.blocked[1].file, 0U);
    EXPECT_TRUE(out.blocked[1].drifted);
    EXPECT_EQ(out.written, 0U);
    EXPECT_FALSE(out.failed);
    EXPECT_EQ(slurp(files[0].path), "saved by an editor");
    EXPECT_EQ(slurp(files[1].path), "old");
    EXPECT_EQ(entries(dir), 3);
}

TEST(EngineReplaceFiles, ALateFailureSaysWhichFilesWereWritten) {
    const TempDir dir;
    const auto files = three_files(dir);
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (path == files[1].path) {
            throw ulsp::core::IoError("test", "cannot replace " + path.string(), "injected");
        }
    });
    EXPECT_TRUE(out.blocked.empty());
    EXPECT_EQ(out.written, 1U);
    ASSERT_TRUE(out.failed);
    EXPECT_EQ(out.failed->file, 1U);
    EXPECT_EQ(slurp(files[0].path), "new");
    EXPECT_EQ(slurp(files[1].path), "old");
    EXPECT_EQ(slurp(files[2].path), "old");
    EXPECT_EQ(entries(dir), 3);
}

#if !defined(_WIN32)
TEST(EngineAtomicWrite, KeepsTheModeOfTheFileItReplaces) {
    const TempDir dir;
    for (const mode_t mode : {0600U, 0640U, 0444U, 0755U, 06755U}) {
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
std::array<char, 4096> staged_name{};
volatile std::sig_atomic_t staged_mode = -1;

void record_staged_mode(int) {
    struct stat seen {};

    if (::stat(staged_name.data(), &seen) == 0) {
        staged_mode = static_cast<std::sig_atomic_t>(seen.st_mode & 07777U);
    }
}

TEST(EngineAtomicWrite, AFullDiskLeavesTheOriginalAndTheStagedTextWasNeverMoreReadable) {
    const TempDir dir;
    const auto file = dir.write("secret.py", "old");
    ASSERT_EQ(::chmod(file.c_str(), 0600), 0);
    const std::string staged = file.string() + ".ulsp-tmp-" + std::to_string(::getpid());
    ASSERT_LT(staged.size(), staged_name.size());
    std::copy(staged.begin(), staged.end(), staged_name.begin());

    struct sigaction action {};

    struct sigaction previous {};

    action.sa_handler = record_staged_mode;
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

// A leftover of a crashed writer, or a link somebody planted under the
// predictable name: neither is written through, nor deleted.
TEST(EngineAtomicWrite, NeverWritesThroughAnExistingTemporaryName) {
    const TempDir dir;
    const auto file = dir.write("a.py", "old");
    const auto victim = dir.write("victim", "precious");
    const fs::path staged = file.string() + ".ulsp-tmp-" + std::to_string(::getpid());
    fs::create_symlink(victim, staged);
    EXPECT_THROW(ulsp::edit::atomic_write(file, "new"), ulsp::core::IoError);
    EXPECT_EQ(slurp(victim), "precious");
    EXPECT_EQ(slurp(file), "old");
    EXPECT_TRUE(fs::is_symlink(staged));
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

constexpr const char* access_acl = "system.posix_acl_access";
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
