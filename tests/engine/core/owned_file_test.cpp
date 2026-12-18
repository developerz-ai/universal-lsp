// Files ulsp creates and reads where somebody else may have put something first:
// a link, a FIFO, a file that appears between a check and an open.
#include "engine/core/owned_file.hpp"
#include "engine/core/private_dir.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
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
    EXPECT_EQ(owned.regular_files(), (std::vector<std::string>{"b", "told"}))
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
    EXPECT_TRUE(owned.regular_files().empty());
    EXPECT_EQ(owned.read("told", 64), std::nullopt);
    EXPECT_EQ(owned.read("fifo", 64), std::nullopt) << "and returns at once";
    owned.replace("told", "mine");
    EXPECT_EQ(slurp(scratch.path() / "victim"), "victim");
    EXPECT_FALSE(fs::is_symlink(dir / "told"));
    EXPECT_EQ(slurp(dir / "told"), "mine");
}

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
