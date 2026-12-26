// A case-only rename leaves the old relative key answering to stat on a
// case-insensitive volume (macOS APFS, Windows NTFS). The walk stats keys from
// its index, so that stale key would keep resolving to the renamed file.
// Every platform runs this suite: on a case-sensitive filesystem both spellings
// genuinely exist after the rename, and the new name is the one that resolves.
#include "../core/temp_dir.hpp"
#include "workspace/dir_reader.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace::detail;

TEST(EngineStatPathCase, CaseOnlyRenameLeavesOnlyTheOnDiskSpelling) {
    ulsp::test::TempDir dir;
    const fs::path old = dir.write("a.c", "int a;\n");
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    const fs::path renamed = dir.path() / "A.c";
    std::error_code ec;
    fs::rename(old, renamed, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto stale_in = stat_in(root.value(), "a.c");
    ASSERT_TRUE(stale_in.has_value()) << stale_in.error().what();
    EXPECT_FALSE(stale_in.value().has_value()) << "a.c is no longer the on-disk name";

    const auto repeated_in = stat_in(root.value(), "a.c");
    ASSERT_TRUE(repeated_in.has_value()) << repeated_in.error().what();
    EXPECT_FALSE(repeated_in.value().has_value()) << "a repeated stat sees the same on-disk name";

    const auto current_in = stat_in(root.value(), "A.c");
    ASSERT_TRUE(current_in.has_value()) << current_in.error().what();
    EXPECT_TRUE(current_in.value().has_value()) << "A.c is the on-disk name";
}

TEST(EngineStatPathCase, NestedCaseOnlyRenameChecksEveryComponent) {
    ulsp::test::TempDir dir;
    const fs::path nested = dir.path() / "src";
    ASSERT_TRUE(fs::create_directory(nested));
    const fs::path old = nested / "a.c";
    {
        std::ofstream file(old, std::ios::binary);
        file << "int a;\n";
    }
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    const fs::path renamed = nested / "A.c";
    std::error_code ec;
    fs::rename(old, renamed, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto stale_in = stat_in(root.value(), "src/a.c");
    ASSERT_TRUE(stale_in.has_value()) << stale_in.error().what();
    EXPECT_FALSE(stale_in.value().has_value()) << "src/a.c is no longer the on-disk name";

    const auto current_in = stat_in(root.value(), "src/A.c");
    ASSERT_TRUE(current_in.has_value()) << current_in.error().what();
    EXPECT_TRUE(current_in.value().has_value()) << "src/A.c is the on-disk name";
}

TEST(EngineStatPathCase, NonAsciiCaseOnlyRenameLeavesOnlyTheStoredName) {
    ulsp::test::TempDir dir;
    const fs::path old = dir.write("\xC3\xA4.c", "int a;\n"); // a-umlaut, lower case
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    const fs::path renamed = dir.path() / "\xC3\x84.c"; // A-umlaut, upper case
    std::error_code ec;
    fs::rename(old, renamed, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto stale_in = stat_in(root.value(), "\xC3\xA4.c");
    ASSERT_TRUE(stale_in.has_value()) << stale_in.error().what();
    EXPECT_FALSE(stale_in.value().has_value())
        << "the stored leaf is the only spelling that resolves";

    const auto current_in = stat_in(root.value(), "\xC3\x84.c");
    ASSERT_TRUE(current_in.has_value()) << current_in.error().what();
    EXPECT_TRUE(current_in.value().has_value());
}

TEST(EngineStatPathCase, DirectoryCaseOnlyRenameDropsTheOldSubtree) {
    ulsp::test::TempDir dir;
    const fs::path old = dir.path() / "src";
    ASSERT_TRUE(fs::create_directory(old));
    const fs::path file = old / "a.c";
    {
        std::ofstream out(file, std::ios::binary);
        out << "int a;\n";
    }
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    const fs::path renamed = dir.path() / "Src";
    std::error_code ec;
    fs::rename(old, renamed, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto stale_in = stat_in(root.value(), "src/a.c");
    ASSERT_TRUE(stale_in.has_value()) << stale_in.error().what();
    EXPECT_FALSE(stale_in.value().has_value()) << "the old directory spelling is stale too";

    const auto current_in = stat_in(root.value(), "Src/a.c");
    ASSERT_TRUE(current_in.has_value()) << current_in.error().what();
    EXPECT_TRUE(current_in.value().has_value());
}

TEST(EngineStatPathCase, RootSpellingIsTheCallersOwnChoice) {
    ulsp::test::TempDir dir;
    dir.write("a.c", "int a;\n");

    // The root is deliberately spelled differently from the directory on disk.
    // On a case-insensitive volume it still resolves: nothing above the relative
    // key is an index key, so its case must not make a file disappear.
    std::string name = dir.path().filename().string();
    for (char& c : name) {
        c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    }
    const fs::path mixed = dir.path().parent_path() / name;
    if (!fs::exists(mixed)) {
        GTEST_SKIP() << "case-sensitive volume: the differently spelled root does not exist";
    }
    const auto root = RootHandle::open(mixed);
    ASSERT_TRUE(root.has_value()) << root.error().what();
    const auto found = stat_in(root.value(), "a.c");
    ASSERT_TRUE(found.has_value()) << found.error().what();
    EXPECT_TRUE(found.value().has_value()) << "the caller's root spelling is never checked";
}

} // namespace
