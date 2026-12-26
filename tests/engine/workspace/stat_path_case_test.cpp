// A case-only rename leaves the old relative key answering to stat on a
// case-insensitive volume (macOS APFS, Windows NTFS). The walk stats keys from
// its index, so that stale key would keep resolving to the renamed file.
// Every platform runs this suite: on a case-sensitive filesystem both spellings
// genuinely exist after the rename, and the new name is the one that resolves.
#include "../core/temp_dir.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/workspace/file_table.hpp"
#include "workspace/dir_reader.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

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
    const auto stale_in = stat_in(root.value(), stale);
    ASSERT_TRUE(stale_in.has_value()) << stale_in.error().what();
    EXPECT_FALSE(stale_in.value().has_value())
        << "the stored leaf is the only spelling that resolves";

    const auto current_in = stat_in(root.value(), current);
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

#if !defined(_WIN32)
TEST(EngineStatPathCase, SymlinkNameIsCheckedInsteadOfItsTargetsBasename) {
    ulsp::test::TempDir dir;
    dir.write("target.c", "int a;\n");
    fs::create_symlink("target.c", dir.path() / "link.c");
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    const auto link = stat_in(root.value(), "link.c");
    ASSERT_TRUE(link.has_value()) << link.error().what();
    ASSERT_TRUE(link.value().has_value());
    EXPECT_EQ(link.value()->kind, EntryKind::symlink);

    fs::rename(dir.path() / "link.c", dir.path() / "Link.c");
    const auto stale = stat_in(root.value(), "link.c");
    ASSERT_TRUE(stale.has_value()) << stale.error().what();
    EXPECT_FALSE(stale.value().has_value());
    const auto current = stat_in(root.value(), "Link.c");
    ASSERT_TRUE(current.has_value()) << current.error().what();
    ASSERT_TRUE(current.value().has_value());
    EXPECT_EQ(current.value()->kind, EntryKind::symlink);
}

TEST(EngineStatPathCase, SearchOnlyParentStillChecksTheLeafSpelling) {
    ulsp::test::TempDir dir;
    const fs::path nested = dir.path() / "src";
    ASSERT_TRUE(fs::create_directory(nested));
    dir.write("src/a.c", "int a;\n");
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    fs::permissions(nested, fs::perms::owner_write | fs::perms::owner_exec);
    std::error_code ec;
    fs::rename(nested / "a.c", nested / "A.c", ec);
    const auto stale = stat_in(root.value(), "src/a.c");
    const auto current = stat_in(root.value(), "src/A.c");
    // Restore before assertions, so even a failure leaves the fixture removable.
    fs::permissions(nested, fs::perms::owner_all);
    ASSERT_FALSE(ec) << ec.message();
    ASSERT_TRUE(stale.has_value()) << stale.error().what();
    EXPECT_FALSE(stale.value().has_value());
    ASSERT_TRUE(current.has_value()) << current.error().what();
    ASSERT_TRUE(current.value().has_value());
    EXPECT_EQ(current.value()->kind, EntryKind::file);
    EXPECT_EQ(current.value()->stat.size, 7U);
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
    const auto exact = stat_in(root.value(), entry.value()->name);
    ASSERT_TRUE(exact.has_value()) << exact.error().what();
    ASSERT_TRUE(exact.value().has_value());
    EXPECT_EQ(exact.value()->kind, entry.value()->kind);
    EXPECT_EQ(exact.value()->stat, *listed.value());
    for (const std::string key : {"*.c", "?.c", "missing.c"}) {
        const auto absent = stat_in(root.value(), key);
        ASSERT_TRUE(absent.has_value()) << absent.error().what();
        EXPECT_FALSE(absent.value().has_value()) << key;
    }
}

void metadata(const RootHandle& root, std::array<ulsp::workspace::FileStat, 3>& stats) {
    const auto path = stat_path(root.path / "a.c");
    ASSERT_TRUE(path.has_value()) << path.error().what();
    ASSERT_TRUE(path.value().has_value());
    stats[0] = path.value()->stat;
    const auto exact = stat_in(root, "a.c");
    ASSERT_TRUE(exact.has_value()) << exact.error().what();
    ASSERT_TRUE(exact.value().has_value());
    stats[1] = exact.value()->stat;
    auto listing = DirReader::open(root, "");
    ASSERT_TRUE(listing.has_value()) << listing.error().what();
    for (;;) {
        const auto entry = listing.value().next();
        ASSERT_TRUE(entry.has_value()) << entry.error().what();
        ASSERT_TRUE(entry.value().has_value()) << "a.c must be listed";
        if (entry.value()->name != "a.c") {
            continue;
        }
        const auto stat = listing.value().stat(*entry.value());
        ASSERT_TRUE(stat.has_value()) << stat.error().what();
        ASSERT_TRUE(stat.value().has_value());
        stats[2] = *stat.value();
        break;
    }
    EXPECT_EQ(stats[0], stats[1]);
    EXPECT_EQ(stats[0], stats[2]);
}

TEST(EngineStatPathCase, EqualSizeAndOldWriteTimeReplacementChangesIdentity) {
    ulsp::test::TempDir dir;
    const auto original = dir.write("a.c", "int a;\n");
    const auto replacement = dir.write("replacement.c", "int b;\n");
    const auto old = fs::file_time_type::clock::now() - std::chrono::hours(24);
    fs::last_write_time(original, old);
    fs::last_write_time(replacement, fs::last_write_time(original));
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    std::array<ulsp::workspace::FileStat, 3> before{}, repeated{}, after{};
    ASSERT_NO_FATAL_FAILURE(metadata(root.value(), before));
    ASSERT_NO_FATAL_FAILURE(metadata(root.value(), repeated));
    EXPECT_EQ(before, repeated);
    const auto moved = ulsp::core::move_file(replacement, original);
    ASSERT_FALSE(moved) << moved.message();
    ASSERT_NO_FATAL_FAILURE(metadata(root.value(), after));
    for (std::size_t i = 0; i < before.size(); ++i) {
        EXPECT_EQ(before[i].size, after[i].size);
        EXPECT_EQ(before[i].mtime_ns, after[i].mtime_ns);
        EXPECT_NE(before[i].inode, after[i].inode);
        EXPECT_NE(ulsp::workspace::signature_of(before[i]),
                  ulsp::workspace::signature_of(after[i]));
    }
}

#if defined(_WIN32)
TEST(EngineStatPathCase, ListingRefillsForASubdirectoryWithATrailingSlash) {
    ulsp::test::TempDir dir;
    const std::string subdir = "src/nested/";
    ASSERT_TRUE(fs::create_directories(dir.path() / subdir));
    std::set<std::string> remaining;
    // The UTF-16 names alone exceed the 64 KiB directory query buffer.
    const std::string prefix(80, 'a');
    for (int i = 0; i < 512; ++i) {
        const auto name = prefix + std::to_string(i) + ".c";
        dir.write(subdir + name, "int a;\n");
        remaining.insert(name);
    }
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    auto listing = DirReader::open(root.value(), subdir);
    ASSERT_TRUE(listing.has_value()) << listing.error().what();
    for (;;) {
        const auto entry = listing.value().next();
        ASSERT_TRUE(entry.has_value()) << entry.error().what();
        if (!entry.value()) {
            break;
        }
        EXPECT_EQ(entry.value()->kind, EntryKind::file);
        ASSERT_EQ(remaining.erase(entry.value()->name), 1U)
            << "unexpected or duplicate entry: " << entry.value()->name;
        SCOPED_TRACE(entry.value()->name);
        const auto listed = listing.value().stat(*entry.value());
        ASSERT_TRUE(listed.has_value()) << listed.error().what();
        ASSERT_TRUE(listed.value().has_value());
        const auto exact = stat_in(root.value(), subdir + entry.value()->name);
        ASSERT_TRUE(exact.has_value()) << exact.error().what();
        ASSERT_TRUE(exact.value().has_value());
        EXPECT_EQ(*listed.value(), exact.value()->stat);
    }
    EXPECT_TRUE(remaining.empty()) << "entries missing after refills: " << remaining.size();
    const auto eof = listing.value().next();
    ASSERT_TRUE(eof.has_value()) << eof.error().what();
    EXPECT_FALSE(eof.value().has_value());
}

TEST(EngineStatPathCase, ListingKeepsTheBufferedIdentityAfterReplacement) {
    ulsp::test::TempDir dir;
    ASSERT_TRUE(fs::create_directory(dir.path() / "src"));
    const auto original = dir.write("src/a.c", "int a;\n");
    const auto replacement = dir.write("replacement.c", "int b;\n");
    fs::last_write_time(replacement, fs::last_write_time(original));
    const auto before = stat_path(original);
    ASSERT_TRUE(before.has_value()) << before.error().what();
    ASSERT_TRUE(before.value().has_value());
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    auto listing = DirReader::open(root.value(), "src/");
    ASSERT_TRUE(listing.has_value()) << listing.error().what();
    const auto entry = listing.value().next();
    ASSERT_TRUE(entry.has_value()) << entry.error().what();
    ASSERT_TRUE(entry.value().has_value());
    ASSERT_EQ(entry.value()->name, "a.c");

    const auto moved = ulsp::core::move_file(replacement, original);
    ASSERT_FALSE(moved) << moved.message();
    const auto after = stat_path(original);
    ASSERT_TRUE(after.has_value()) << after.error().what();
    ASSERT_TRUE(after.value().has_value());
    ASSERT_EQ(before.value()->stat.size, after.value()->stat.size);
    ASSERT_EQ(before.value()->stat.mtime_ns, after.value()->stat.mtime_ns);
    ASSERT_NE(before.value()->stat.inode, after.value()->stat.inode);

    const auto listed = listing.value().stat(*entry.value());
    ASSERT_TRUE(listed.has_value()) << listed.error().what();
    ASSERT_TRUE(listed.value().has_value());
    EXPECT_EQ(*listed.value(), before.value()->stat);
}

TEST(EngineStatPathCase, ListingIdentifiesAFileThatDeniesDataOpens) {
    ulsp::test::TempDir dir;
    const auto file = dir.write("a.c", "int a;\n");
    const auto root = RootHandle::open(dir.path());
    ASSERT_TRUE(root.has_value()) << root.error().what();
    const auto before = stat_path(file);
    ASSERT_TRUE(before.has_value()) << before.error().what();
    ASSERT_TRUE(before.value().has_value());
    const auto locked = ulsp::core::own_handle(::CreateFileW(
        file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    ASSERT_TRUE(locked) << ::GetLastError();
    const auto denied =
        ulsp::core::own_handle(::CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    const DWORD error = ::GetLastError();
    ASSERT_FALSE(denied);
    EXPECT_EQ(error, static_cast<DWORD>(ERROR_SHARING_VIOLATION));
    auto listing = DirReader::open(root.value(), "");
    ASSERT_TRUE(listing.has_value()) << listing.error().what();
    const auto entry = listing.value().next();
    ASSERT_TRUE(entry.has_value()) << entry.error().what();
    ASSERT_TRUE(entry.value().has_value());
    EXPECT_EQ(entry.value()->name, "a.c");
    const auto listed = listing.value().stat(*entry.value());
    ASSERT_TRUE(listed.has_value()) << listed.error().what();
    ASSERT_TRUE(listed.value().has_value());
    EXPECT_EQ(*listed.value(), before.value()->stat);
}
#endif

} // namespace
