// `.git/index` without git: every format against what real git says is in it
// (scripts/fixtures/git-index.ts), the questions the walk asks of the list, and bytes
// nobody vouches for — every byte of every fixture changed, every length cut.
#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/workspace/git_index.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;
using ulsp::core::IntegrityError;

const fs::path fixtures = ULSP_GIT_INDEX_FIXTURES;

std::string slurp(const fs::path& path) {
    return std::string(ulsp::core::MappedFile::open(path).value().view());
}

GitLayout layout_of(const fs::path& git_dir) {
    return {git_dir, git_dir, git_dir};
}

std::vector<std::string> files_of(const TrackedFiles& tracked) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < tracked.size(); ++i) {
        out.emplace_back(tracked.path(i));
    }
    return out;
}

class GitIndexFixture : public testing::TestWithParam<const char*> {
protected:
    fs::path dir() const { return fixtures / GetParam(); }

    ObjectFormat format() const {
        return std::string_view(GetParam()) == "sha256" ? ObjectFormat::sha256 : ObjectFormat::sha1;
    }

    /// The bytes of the shared index, "" for one that is not split.
    std::string shared() const {
        for (const auto& entry : fs::directory_iterator(dir())) {
            if (entry.path().filename().string().starts_with("sharedindex.")) {
                return slurp(entry.path());
            }
        }
        return {};
    }
};

TEST_P(GitIndexFixture, TracksWhatGitSaysItTracks) {
    std::vector<std::string> files;
    std::vector<std::string> submodules;
    std::ifstream expected(dir() / "expected");
    for (std::string line; std::getline(expected, line);) {
        const std::string path = line.substr(line.find(' ') + 1);
        (line.starts_with("file ") ? files : submodules).push_back(path);
    }
    ASSERT_FALSE(files.empty());

    const TrackedFiles tracked = read_git_index(layout_of(dir()));

    EXPECT_EQ(files_of(tracked), files);
    for (const std::string& path : files) {
        EXPECT_TRUE(tracked.contains(path)) << path;
        EXPECT_FALSE(tracked.submodule(path)) << path;
    }
    for (const std::string& path : submodules) {
        EXPECT_TRUE(tracked.submodule(path)) << path;
        EXPECT_FALSE(tracked.contains(path)) << path;
    }
}

/// Whatever the bytes are: a list in git's order, or an IntegrityError.
void expect_list_or_error(std::string_view index, ObjectFormat format, std::string_view shared) {
    try {
        const auto files =
            files_of(parse_git_index(index, format, [&](const std::string&) { return shared; }));
        EXPECT_TRUE(std::ranges::is_sorted(files));
    } catch (const IntegrityError& e) {
        EXPECT_FALSE(e.problem().empty());
    }
}

TEST_P(GitIndexFixture, ADamagedOneIsAnErrorAndNeverACrash) {
    const std::string index = slurp(dir() / "index");
    const std::string base = shared();
    for (std::size_t at = 0; at < index.size(); ++at) {
        for (const int change : {0x01, 0x40, 0x80, 0xFF}) {
            std::string bytes = index;
            bytes[at] = static_cast<char>(static_cast<unsigned char>(bytes[at]) ^ change);
            expect_list_or_error(bytes, format(), base);
        }
    }
    for (std::size_t at = 0; at < base.size(); ++at) {
        std::string bytes = base;
        bytes[at] = static_cast<char>(static_cast<unsigned char>(bytes[at]) ^ 0xFF);
        expect_list_or_error(index, format(), bytes);
    }
    // A cut is an error, or falls among the extensions, after every path: never a shorter list.
    const SharedIndex with_base = [&](const std::string&) { return std::string_view(base); };
    const auto whole = files_of(parse_git_index(index, format(), with_base));
    std::size_t accepted = 0;
    for (std::size_t length = 0; length < index.size(); ++length) {
        try {
            EXPECT_EQ(files_of(parse_git_index(index.substr(0, length), format(), with_base)),
                      whole)
                << "cut to " << length << " bytes";
            ++accepted;
        } catch (const IntegrityError& e) {
            EXPECT_FALSE(e.problem().empty());
        }
    }
    EXPECT_LE(accepted, 2U);
}

INSTANTIATE_TEST_SUITE_P(Formats, GitIndexFixture,
                         testing::Values("format-2", "format-3", "format-4", "sha256", "conflict",
                                         "links", "split", "sparse"),
                         [](const auto& of) {
                             std::string name = of.param;
                             std::erase(name, '-');
                             return name;
                         });

TEST(EngineGitIndex, UnderIsTheDirectoryAndNotItsNeighbours) {
    const TrackedFiles tracked = read_git_index(layout_of(fixtures / "format-4"));
    const auto under = [&](std::string_view dir) {
        std::vector<std::string> out;
        const auto range = tracked.under(dir);
        for (std::size_t i = range.begin; i < range.end; ++i) {
            out.emplace_back(tracked.path(i));
        }
        return out;
    };
    // `deps.md` and `deps0` sort on either side of what is in `deps/`.
    EXPECT_EQ(under("deps"),
              (std::vector<std::string>{"deps/a.c", "deps/deep/b.c", "deps/deep/c.c"}));
    EXPECT_EQ(under("src/deps"), (std::vector<std::string>{"src/deps/a.ts", "src/deps/b.ts"}));
    EXPECT_TRUE(tracked.under("dep").empty());
    EXPECT_TRUE(tracked.under("zzz").empty());
    EXPECT_TRUE(TrackedFiles().under("deps").empty());
    EXPECT_FALSE(TrackedFiles().contains("deps/a.c"));
}

TEST(EngineGitIndex, ARepositoryWithoutAnIndexTracksNothing) {
    const ulsp::test::TempDir dir;
    EXPECT_EQ(read_git_index(layout_of(dir.path())).size(), 0U);
}

std::string problem_of(const fs::path& git_dir) {
    try {
        static_cast<void>(read_git_index(layout_of(git_dir)));
    } catch (const IntegrityError& e) {
        return e.problem();
    }
    return "<no error>";
}

TEST(EngineGitIndex, WhatItDoesNotReadIsNamed) {
    const ulsp::test::TempDir dir;
    std::string index = slurp(fixtures / "format-2" / "index");
    index[7] = 5;
    dir.write("index", index);
    EXPECT_EQ(problem_of(dir.path()), "its format is 5; ulsp reads 2, 3 and 4");

    index = slurp(fixtures / "format-2" / "index");
    index.insert(index.size() - 20, std::string("zzzz\0\0\0\2ab", 10));
    dir.write("index", index);
    EXPECT_EQ(problem_of(dir.path()), "it needs the extension 'zzzz', which ulsp does not read");
    index.replace(index.find("zzzz"), 4, "ZZZZ");
    dir.write("index", index);
    EXPECT_EQ(problem_of(dir.path()), "<no error>") << "an optional extension is skipped";

    dir.write("config", "[extensions]\n\tobjectFormat = sha512\n");
    EXPECT_EQ(problem_of(dir.path()),
              "the repository's object format is 'sha512'; ulsp reads sha1 and sha256");
}

TEST(EngineGitIndex, ASplitIndexWithoutItsSharedOneIsAnError) {
    const ulsp::test::TempDir dir;
    dir.write("index", slurp(fixtures / "split" / "index"));
    EXPECT_NE(problem_of(dir.path()).find("sharedindex."), std::string::npos);
    EXPECT_NE(problem_of(dir.path()).find("is missing"), std::string::npos);
}

TEST(EngineGitIndex, OnlyARegularFileIsRead) {
    const ulsp::test::TempDir dir;
    fs::create_directories(dir.path() / "index");
    EXPECT_NE(problem_of(dir.path()).find("is not a regular file"), std::string::npos);
}

/// An entry of format 4 as git writes it: no stat data, a regular file.
std::string entry(std::string_view drop, std::string_view rest) {
    std::string out(62, '\0');
    out[26] = static_cast<char>(0x81); // 0100644
    out[27] = static_cast<char>(0xA4);
    return out + std::string(drop) + std::string(rest) + '\0';
}

std::string format_4(const std::vector<std::string>& entries, std::uint32_t count) {
    std::string out("DIRC\0\0\0\4", 8);
    for (const int shift : {24, 16, 8, 0}) {
        out += static_cast<char>((count >> shift) & 0xFFU);
    }
    for (const std::string& e : entries) {
        out += e;
    }
    return out + std::string(20, '\0');
}

std::string problem_in(const std::string& index, const std::string& shared = {}) {
    try {
        static_cast<void>(
            parse_git_index(index, ObjectFormat::sha1,
                            [&](const std::string&) -> std::string_view { return shared; }));
    } catch (const IntegrityError& e) {
        return e.problem();
    }
    return "<no error>";
}

TEST(EngineGitIndex, NumbersInTheFileAreNotTrusted) {
    const std::string none(1, '\0');
    EXPECT_EQ(problem_in(format_4({entry(none, "a.c"), entry("\1", "h")}, 2)), "<no error>");
    EXPECT_NE(problem_in(format_4({entry(none, "a.c")}, 0xFFFFFFFFU)).find("it ends at byte"),
              std::string::npos)
        << "more entries than bytes";
    EXPECT_EQ(problem_in(format_4({entry("\5", "a.c")}, 1)),
              "an entry drops 5 bytes of a path of 0");
    EXPECT_NE(problem_in(format_4({entry("\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\x7F", "a")}, 1))
                  .find("an entry drops"),
              std::string::npos);
    EXPECT_EQ(problem_in(format_4({entry(none, "b.c"), entry("\3", "a.c")}, 2)),
              "'a.c' comes after 'b.c'");
    EXPECT_NE(problem_in(format_4({entry(none, std::string(5000, 'a'))}, 1)).find("over 4096"),
              std::string::npos);
    EXPECT_EQ(problem_in(format_4({entry(none, "")}, 1)), "an entry has no path");
}

// 63 bytes say another path of 4 000: a small file must not become gigabytes of text.
TEST(EngineGitIndex, ASharedIndexNamesNoMoreTextThanAnother) {
    const std::string none(1, '\0');
    constexpr std::uint32_t times = 140'000;
    std::vector<std::string> entries(times, entry(none, ""));
    entries.front() = entry(none, std::string(4000, 'a'));
    std::string split = format_4({}, 0);
    split.insert(split.size() - 20, std::string("link\0\0\0\x14", 8) + std::string(20, '\1'));
    EXPECT_EQ(problem_in(split, format_4(entries, times)), "its paths are over 512 MiB of text");
    entries.resize(1);
    EXPECT_EQ(problem_in(split, format_4(entries, 1)), "<no error>");
}

} // namespace
