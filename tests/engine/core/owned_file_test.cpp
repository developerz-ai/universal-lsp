// Files ulsp creates and reads where somebody else may have put something first:
// a link, a FIFO, a file that appears between a check and an open.
#include "engine/core/owned_file.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::core::FileExists;
using ulsp::core::NewFile;
using ulsp::core::read_regular_file;
using ulsp::core::replace_file;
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

TEST(EngineOwnedFile, AReplacementTakesTheNameNotWhatALinkThereNames) {
    const TempDir dir;
    replace_file(dir.path(), "told", "first");
    EXPECT_EQ(slurp(dir.path() / "told"), "first");
    replace_file(dir.path(), "told", "second");
    EXPECT_EQ(slurp(dir.path() / "told"), "second");
#if !defined(_WIN32)
    std::ofstream(dir.path() / "victim") << "victim";
    fs::remove(dir.path() / "told");
    fs::create_symlink(dir.path() / "victim", dir.path() / "told");
    replace_file(dir.path(), "told", "third");
    EXPECT_EQ(slurp(dir.path() / "victim"), "victim");
    EXPECT_FALSE(fs::is_symlink(dir.path() / "told"));
    EXPECT_EQ(slurp(dir.path() / "told"), "third");
#endif
#if defined(_WIN32)
    constexpr std::ptrdiff_t files = 1;
#else
    constexpr std::ptrdiff_t files = 2; // and the victim
#endif
    EXPECT_EQ(std::distance(fs::directory_iterator(dir.path()), fs::directory_iterator()), files)
        << "no staged file is left behind";
}

} // namespace
