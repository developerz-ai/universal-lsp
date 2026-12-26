// A case-only rename leaves the old relative key answering to stat on a
// case-insensitive volume (macOS APFS, Windows NTFS). A changed path is asked by
// its key, so that stale key would keep resolving to the renamed file.
// Every platform runs this suite: on a case-sensitive filesystem both spellings
// genuinely exist after the rename, and the new name is the one that resolves.
#include "../core/temp_dir.hpp"
#include "engine/core/path_encoding.hpp"
#include "workspace/dir_reader.hpp"
#include "workspace/stored_names.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace::detail;

/// What a batch of changes that names `key` finds there.
auto stat_now(const fs::path& root, const std::string& key) {
    return StoredNames().stat(root, key);
}

TEST(EngineStatPathCase, CaseOnlyRenameLeavesOnlyTheOnDiskSpelling) {
    ulsp::test::TempDir dir;
    const fs::path old = dir.write("a.c", "int a;\n");
    const fs::path renamed = dir.path() / "A.c";
    std::error_code ec;
    fs::rename(old, renamed, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto stale_in = stat_now(dir.path(), "a.c");
    ASSERT_TRUE(stale_in.has_value()) << stale_in.error().what();
    EXPECT_FALSE(stale_in.value().has_value()) << "a.c is no longer the on-disk name";

    const auto repeated_in = stat_now(dir.path(), "a.c");
    ASSERT_TRUE(repeated_in.has_value()) << repeated_in.error().what();
    EXPECT_FALSE(repeated_in.value().has_value()) << "a repeated stat sees the same on-disk name";

    const auto current_in = stat_now(dir.path(), "A.c");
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
    const fs::path renamed = nested / "A.c";
    std::error_code ec;
    fs::rename(old, renamed, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto stale_in = stat_now(dir.path(), "src/a.c");
    ASSERT_TRUE(stale_in.has_value()) << stale_in.error().what();
    EXPECT_FALSE(stale_in.value().has_value()) << "src/a.c is no longer the on-disk name";

    const auto current_in = stat_now(dir.path(), "src/A.c");
    ASSERT_TRUE(current_in.has_value()) << current_in.error().what();
    EXPECT_TRUE(current_in.value().has_value()) << "src/A.c is the on-disk name";
}

TEST(EngineStatPathCase, NonAsciiCaseOnlyRenameLeavesOnlyTheStoredName) {
    ulsp::test::TempDir dir;
    const fs::path old = dir.path() / ulsp::core::path_from_utf8("\xC3\xA4.c");
    {
        std::ofstream file(old, std::ios::binary);
        file << "int a;\n";
        ASSERT_TRUE(file.good());
    }
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    const fs::path renamed = dir.path() / ulsp::core::path_from_utf8("\xC3\x84.c");
    std::error_code ec;
    fs::rename(old, renamed, ec);
    ASSERT_FALSE(ec) << ec.message();

    auto listing = DirReader::open(root.value(), "");
    ASSERT_TRUE(listing.has_value()) << listing.error().what();
    const auto entry = listing.value().next();
    ASSERT_TRUE(entry.has_value()) << entry.error().what();
    ASSERT_TRUE(entry.value().has_value());
    const std::string current = entry.value()->name;
    std::string stale = current;
    // HFS+ lists A + combining diaeresis; other volumes may preserve precomposed Ä.
    if (stale.starts_with("\xC3\x84")) {
        stale.replace(0, 2, "\xC3\xA4");
    } else {
        ASSERT_TRUE(stale.starts_with("A\xCC\x88")) << stale;
        stale[0] = 'a';
    }
    const auto stale_in = stat_now(dir.path(), stale);
    ASSERT_TRUE(stale_in.has_value()) << stale_in.error().what();
    EXPECT_FALSE(stale_in.value().has_value())
        << "the stored leaf is the only spelling that resolves";

    const auto current_in = stat_now(dir.path(), current);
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
    const fs::path renamed = dir.path() / "Src";
    std::error_code ec;
    fs::rename(old, renamed, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto stale_in = stat_now(dir.path(), "src/a.c");
    ASSERT_TRUE(stale_in.has_value()) << stale_in.error().what();
    EXPECT_FALSE(stale_in.value().has_value()) << "the old directory spelling is stale too";

    const auto current_in = stat_now(dir.path(), "Src/a.c");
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
    const auto found = stat_now(mixed, "a.c");
    ASSERT_TRUE(found.has_value()) << found.error().what();
    EXPECT_TRUE(found.value().has_value()) << "the caller's root spelling is never checked";
}

#if !defined(_WIN32)
TEST(EngineStatPathCase, SymlinkNameIsCheckedInsteadOfItsTargetsBasename) {
    ulsp::test::TempDir dir;
    dir.write("target.c", "int a;\n");
    fs::create_symlink("target.c", dir.path() / "link.c");
    const auto link = stat_now(dir.path(), "link.c");
    ASSERT_TRUE(link.has_value()) << link.error().what();
    ASSERT_TRUE(link.value().has_value());
    EXPECT_EQ(link.value()->kind, EntryKind::symlink);

    fs::rename(dir.path() / "link.c", dir.path() / "Link.c");
    const auto stale = stat_now(dir.path(), "link.c");
    ASSERT_TRUE(stale.has_value()) << stale.error().what();
    EXPECT_FALSE(stale.value().has_value());
    const auto current = stat_now(dir.path(), "Link.c");
    ASSERT_TRUE(current.has_value()) << current.error().what();
    ASSERT_TRUE(current.value().has_value());
    EXPECT_EQ(current.value()->kind, EntryKind::symlink);
}
#endif

TEST(EngineStatPathCase, ExactLookupReturnsTheSameMetadataAsTheListing) {
    ulsp::test::TempDir dir;
    dir.write("a.c", "int a;\n");
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    auto listing = DirReader::open(root.value(), "");
    ASSERT_TRUE(listing.has_value()) << listing.error().what();
    const auto entry = listing.value().next();
    ASSERT_TRUE(entry.has_value()) << entry.error().what();
    ASSERT_TRUE(entry.value().has_value());
    const auto listed = listing.value().stat(*entry.value());
    ASSERT_TRUE(listed.has_value()) << listed.error().what();
    ASSERT_TRUE(listed.value().has_value());
    const auto exact = stat_now(dir.path(), entry.value()->name);
    ASSERT_TRUE(exact.has_value()) << exact.error().what();
    ASSERT_TRUE(exact.value().has_value());
    EXPECT_EQ(exact.value()->kind, entry.value()->kind);
    EXPECT_EQ(exact.value()->stat, *listed.value());
    for (const std::string key : {"*.c", "?.c", "missing.c"}) {
        const auto absent = stat_now(dir.path(), key);
        ASSERT_TRUE(absent.has_value()) << absent.error().what();
        EXPECT_FALSE(absent.value().has_value()) << key;
    }
}

} // namespace
