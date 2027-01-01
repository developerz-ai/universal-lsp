// edit::replace_files writes several source files as one edit: all of them are
// checked first, and a save made meanwhile by another program is never lost.
#include "edit_files.hpp"
#include "engine/core/error.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/text_edit.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::test::entries;
using ulsp::test::save_by_rename;
using ulsp::test::slurp;
using ulsp::test::TempDir;
using ulsp::test::three_files;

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

// A hook is run by the next commit, and an `ulsp.toml` can have `.git` indexed.
TEST(EngineReplaceFiles, NothingThatVersionControlKeeps) {
    const TempDir dir;
    auto files = three_files(dir);
    dir.write("store/shop/HEAD", "ref: refs/heads/main\n"); // a bare repository has any name
    dir.write("store/shop/objects/x", "");
    dir.write("store/shop/refs/x", "");
    for (const std::string hook : {".git/hooks/p.ts", "sub/.HG/p.ts", "store/shop/hooks/p.ts"}) {
        files[1].path = dir.write(hook, "old");
        const auto out = ulsp::edit::replace_files(files, {}, dir.path());
        ASSERT_EQ(out.blocked.size(), 1U) << hook;
        EXPECT_EQ(out.blocked[0].file, 1U);
        EXPECT_EQ(out.blocked[0].problem, hook + " is version control's own, and is not written");
        EXPECT_EQ(out.written, 0U);
        for (const auto& file : files) {
            EXPECT_EQ(slurp(file.path), "old") << file.path;
        }
    }
}

// Windows makes no directory whose path is longer than 247 characters, and the staging one is
// beside the file: what its name says for a crash may not keep the file from being edited.
TEST(EngineReplaceFiles, AFileFarDown) {
    const TempDir dir;
    constexpr std::size_t length = 215; // of a directory, in which a file may still be called much
    auto deep = dir.path();
    while (deep.native().size() + 2 < length) {
        deep /= std::string(std::min<std::size_t>(length - deep.native().size() - 1, 40), 'd');
    }
    fs::create_directories(deep);
    const auto file = deep / "a.ts";
    std::ofstream(file, std::ios::binary) << "old";
    const auto out =
        ulsp::edit::replace_files(std::vector<ulsp::edit::Replacement>{{file, "old", "new"}});
    EXPECT_TRUE(out.blocked.empty()) << out.blocked[0].problem;
    EXPECT_EQ(slurp(file), "new");
}

TEST(EngineReplaceFiles, EveryFileThatCannotBeReplacedIsNamedAndNoneIsWritten) {
    const TempDir dir;
    const auto files = three_files(dir);
    std::ofstream(files[0].path, std::ios::binary) << "saved by an editor";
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

// Whoever made it so did not want it written. A swap asks its directory alone.
TEST(EngineReplaceFiles, AFileThatIsReadOnlyIsNamedAndNoneIsWritten) {
#if !defined(_WIN32)
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes any file";
    }
#endif
    const TempDir dir;
    const auto files = three_files(dir);
    constexpr auto write =
        fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write;
    fs::permissions(files[1].path, write, fs::perm_options::remove);
    const auto out = ulsp::edit::replace_files(files);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_EQ(out.blocked[0].file, 1U);
    EXPECT_FALSE(out.blocked[0].drifted);
    EXPECT_NE(out.blocked[0].problem.find(ulsp::core::path_to_utf8(files[1].path)),
              std::string::npos)
        << out.blocked[0].problem;
    EXPECT_NE(out.blocked[0].fix.find("writable"), std::string::npos) << out.blocked[0].fix;
    EXPECT_EQ(out.written, 0U);
    for (const auto& f : files) {
        EXPECT_EQ(slurp(f.path), "old");
    }
    EXPECT_EQ(fs::status(files[1].path).permissions() & write, fs::perms::none);
    EXPECT_EQ(entries(dir), 3);
    fs::permissions(files[1].path, fs::perms::owner_write, fs::perm_options::add); // to remove it
    EXPECT_EQ(ulsp::edit::replace_files(files).written, 3U);
}

TEST(EngineReplaceFiles, ALateFailurePutsBackWhatWasWritten) {
    const TempDir dir;
    const auto files = three_files(dir);
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (path == files[1].path) {
            throw ulsp::core::IoError("test", "cannot replace " + path.string(), "injected");
        }
    });
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_EQ(out.blocked[0].file, 1U);
    EXPECT_FALSE(out.blocked[0].drifted);
    EXPECT_FALSE(out.failed);
    EXPECT_EQ(out.written, 0U);
    for (const auto& f : files) {
        EXPECT_EQ(slurp(f.path), "old");
    }
    EXPECT_EQ(entries(dir), 3);
}

// Nor can the disk take the old text back: that one file has the new one, and nobody else. The old
// file, with the names it has, is the only one there is of it.
TEST(EngineReplaceFiles, WhatCannotGoBackIsCountedAndKept) {
    const TempDir dir;
    const auto files = three_files(dir);
    const auto other = dir.path() / "other";
    fs::create_hard_link(files[0].path, other);
    bool full = false;
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        full = full || path == files[2].path;
        if (full && path != files[1].path) {
            throw ulsp::core::IoError("test", "cannot replace " + path.string(), "injected");
        }
    });
    ASSERT_TRUE(out.failed);
    EXPECT_EQ(out.failed->file, 2U);
    EXPECT_EQ(out.written, 1U);
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0].file, 0U);
    EXPECT_FALSE(out.left[0].drifted);
    EXPECT_EQ(slurp(files[0].path), "new");
    EXPECT_EQ(slurp(files[1].path), "old");
    EXPECT_EQ(slurp(files[2].path), "old");
    const auto kept = ulsp::test::kept_copy(out.left[0].problem);
    ASSERT_TRUE(fs::exists(kept)) << out.left[0].problem;
    EXPECT_TRUE(fs::equivalent(kept, other));
    EXPECT_EQ(entries(dir), 5) << "the files, the other name, and what the old one is kept in";
}

// Somebody removes a file that was written, and a later one cannot be: who did that has seen the
// new text and not the old one, of which there is no other copy.
TEST(EngineReplaceFiles, AnOldFileWhoseNewOneIsGoneIsKept) {
    const TempDir dir;
    const auto files = three_files(dir);
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (path == files[2].path) {
            fs::remove(files[0].path);
            throw ulsp::core::IoError("test", "cannot replace " + path.string(), "injected");
        }
    });
    ASSERT_TRUE(out.failed);
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0].file, 0U);
    EXPECT_NE(out.left[0].problem.find("is gone since it was written"), std::string::npos);
    EXPECT_EQ(slurp(ulsp::test::kept_copy(out.left[0].problem)), "old") << out.left[0].problem;
    EXPECT_FALSE(fs::exists(files[0].path)) << "nor is it made again behind who removed it";
    EXPECT_EQ(slurp(files[1].path), "old");
    EXPECT_EQ(slurp(files[2].path), "old");
}

// Somebody has read the new text and saved it with a change of his own: that is not taken back.
TEST(EngineReplaceFiles, ASaveOfAWrittenFileStaysWhenTheOthersGoBack) {
    for (const bool late : {false, true}) { // also between the look and the swap
        const TempDir dir;
        const auto files = three_files(dir);
        bool stopped = false;
        bool saved = false;
        const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
            stopped = stopped || path == files[2].path;
            if (stopped && path == files[late ? 0 : 2].path && !std::exchange(saved, true)) {
                save_by_rename(files[0].path, "saved by an editor");
            }
            if (path == files[2].path) {
                throw ulsp::core::IoError("test", "cannot replace " + path.string(), "injected");
            }
        });
        EXPECT_EQ(slurp(files[0].path), "saved by an editor");
        EXPECT_EQ(slurp(files[1].path), "old");
        EXPECT_EQ(slurp(files[2].path), "old");
        EXPECT_TRUE(out.failed);
        ASSERT_EQ(out.left.size(), 1U);
        EXPECT_EQ(out.left[0].file, 0U);
        EXPECT_TRUE(out.left[0].drifted);
        EXPECT_EQ(entries(dir), 3);
    }
}

// The last moment: the file was checked, and is saved before it is replaced.
TEST(EngineReplaceFiles, ASaveRightBeforeAReplacementSurvivesIt) {
    for (const bool in_place : {false, true}) {
        const TempDir dir;
        const auto files = three_files(dir);
        bool saved = false;
        const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
            if (path != files[1].path || std::exchange(saved, true)) {
                return;
            }
            if (in_place) {
                std::ofstream(path, std::ios::binary) << "saved by an editor";
            } else {
                save_by_rename(path, "saved by an editor");
            }
        });
        EXPECT_FALSE(out.failed);
        EXPECT_EQ(out.written, 0U);
        ASSERT_EQ(out.blocked.size(), 1U);
        EXPECT_EQ(out.blocked[0].file, 1U);
        EXPECT_TRUE(out.blocked[0].drifted);
        EXPECT_EQ(slurp(files[0].path), "old");
        EXPECT_EQ(slurp(files[1].path), "saved by an editor");
        EXPECT_EQ(slurp(files[2].path), "old");
        EXPECT_EQ(entries(dir), 3);
    }
}

TEST(EngineReplaceFiles, ASaveOfTheFirstFileRefusesTheWholeEdit) {
    const TempDir dir;
    const auto files = three_files(dir);
    bool saved = false;
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (!std::exchange(saved, true)) {
            save_by_rename(path, "saved by an editor");
        }
    });
    EXPECT_EQ(out.written, 0U);
    EXPECT_FALSE(out.failed);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_EQ(out.blocked[0].file, 0U);
    EXPECT_TRUE(out.blocked[0].drifted);
    EXPECT_EQ(slurp(files[0].path), "saved by an editor");
    EXPECT_EQ(entries(dir), 3);
}

TEST(EngineReplaceFiles, ASaveSinceTheBatchWasCheckedStopsTheNextFile) {
    const TempDir dir;
    const auto files = three_files(dir);
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        EXPECT_NE(path, files[2].path) << "the save is seen before the replacement starts";
        if (path == files[1].path) {
            save_by_rename(files[2].path, "saved by an editor");
        }
    });
    EXPECT_FALSE(out.failed);
    EXPECT_EQ(out.written, 0U);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_EQ(out.blocked[0].file, 2U);
    EXPECT_TRUE(out.blocked[0].drifted);
    EXPECT_EQ(slurp(files[0].path), "old");
    EXPECT_EQ(slurp(files[1].path), "old");
    EXPECT_EQ(slurp(files[2].path), "saved by an editor");
    EXPECT_EQ(entries(dir), 3);
}

#if !defined(_WIN32)
// An editor saves in bursts while edits are published. A save that was not lost
// is what the next edit reads, once a whole round has started after it.
TEST(EngineReplaceFiles, NoSaveIsLostToARace) {
    const TempDir dir;
    const auto file = dir.write("a.ts", "0");
    constexpr int saves = 150;
    std::atomic<int> read{0};
    std::atomic<int> rounds{0};
    std::atomic<bool> done{false};
    int lost = 0;
    std::thread editor([&] {
        for (int i = 1; i <= saves; ++i) {
            save_by_rename(file, std::to_string(i));
            if (i % 3 == 0) {
                for (const int from = rounds; read != i && rounds < from + 2;) {
                    std::this_thread::yield();
                }
                lost += read != i ? 1 : 0;
            }
        }
        done = true;
    });
    std::ptrdiff_t kept = 0; // the older of two saves that came during one edit
    while (!done) {
        std::string before = slurp(file);
        if (before != "edit") {
            read = std::stoi(before);
        }
        const std::vector<ulsp::edit::Replacement> edit{{file, std::move(before), "edit"}};
        const auto out = ulsp::edit::replace_files(edit);
        // Not written, or written and never put back: either way the copy is named.
        const auto* stopped = ulsp::test::stopped_by(out);
        if (stopped != nullptr && !stopped->drifted) {
            const std::string copy = slurp(ulsp::test::kept_copy(stopped->problem));
            const int save = std::atoi(copy.c_str());
            EXPECT_TRUE(save >= 1 && save <= saves && copy == std::to_string(save)) << copy;
            ++kept;
        }
        ++rounds;
    }
    editor.join();
    EXPECT_EQ(lost, 0);
    EXPECT_EQ(entries(dir), 1 + kept);
}

// A link is put back as the link it was, and the same file keeps its other names.
TEST(EngineReplaceFiles, ASaveSeenLateKeepsTheLinksOfTheFile) {
    const TempDir dir;
    const auto target = dir.write("target", "old");
    const fs::path link = dir.path() / "link.ts";
    const fs::path other = dir.path() / "other";
    fs::create_symlink("target", link);
    fs::create_hard_link(target, other);
    for (const auto& file : {link, target}) {
        std::ofstream(target, std::ios::binary) << "old";
        const std::vector<ulsp::edit::Replacement> files{{file, "old", "new"}};
        const auto out =
            ulsp::edit::replace_files(files, [&, saved = false](const fs::path&) mutable {
                if (!std::exchange(saved, true)) {
                    std::ofstream(target, std::ios::binary) << "saved by an editor";
                }
            });
        EXPECT_EQ(out.written, 0U);
        EXPECT_EQ(out.blocked.size(), 1U);
        EXPECT_TRUE(fs::is_symlink(link));
        EXPECT_TRUE(fs::equivalent(target, other));
        EXPECT_EQ(slurp(link), "saved by an editor");
    }
    EXPECT_EQ(entries(dir), 3);
}

// The check itself can fail, and the files written before it go back.
TEST(EngineReplaceFiles, AFileThatBecomesUnreadableIsAReportedFailure) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root reads any file";
    }
    const TempDir dir;
    const auto files = three_files(dir);
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (path == files[0].path) {
            fs::permissions(files[1].path, fs::perms::none);
        }
    });
    EXPECT_EQ(out.written, 0U);
    EXPECT_FALSE(out.failed);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_EQ(out.blocked[0].file, 1U);
    EXPECT_FALSE(out.blocked[0].drifted);
    EXPECT_EQ(slurp(files[0].path), "old");
    EXPECT_EQ(ulsp::edit::replace_files(std::span(files).subspan(1, 1)).blocked.size(), 1U);
    EXPECT_EQ(entries(dir), 3);
}

// Replaced by something that is no readable file: that goes back as well.
TEST(EngineReplaceFiles, WhatTookTheFilesPlaceGoesBackEvenUnreadable) {
    const TempDir dir;
    const std::vector<ulsp::edit::Replacement> files{{dir.write("a.ts", "old"), "old", "new"}};
    const auto out =
        ulsp::edit::replace_files(files, [replaced = false](const fs::path& path) mutable {
            if (!std::exchange(replaced, true)) {
                fs::remove(path);
                fs::create_symlink("nowhere", path);
            }
        });
    EXPECT_EQ(out.written, 0U);
    EXPECT_EQ(out.blocked.size(), 1U);
    EXPECT_FALSE(out.failed);
    EXPECT_EQ(fs::read_symlink(files[0].path), "nowhere");
    EXPECT_EQ(entries(dir), 1);
}

// It is the old file that comes back, not a copy: its other names are of it still.
TEST(EngineReplaceFiles, AFileThatGoesBackIsTheOneThatWasThere) {
    const TempDir dir;
    const auto files = three_files(dir);
    const fs::path other = dir.path() / "other";
    fs::create_hard_link(files[0].path, other);
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (path == files[1].path) {
            throw ulsp::core::IoError("test", "cannot replace " + path.string(), "injected");
        }
    });
    EXPECT_EQ(out.written, 0U);
    EXPECT_TRUE(fs::equivalent(files[0].path, other));
    EXPECT_EQ(entries(dir), 4);
}

// It holds its new text, which is the old one: that says nothing of whether it was written.
TEST(EngineReplaceFiles, AFileThatWasToStayAsItIsIsNotLeftWritten) {
    const TempDir dir;
    const std::vector<ulsp::edit::Replacement> files{{dir.write("a.ts", "old"), "old", "old"}};
    const auto out = ulsp::edit::replace_files(files, [](const fs::path& path) {
        throw ulsp::core::IoError("test", "cannot replace " + path.string(), "injected");
    });
    EXPECT_EQ(out.written, 0U);
    EXPECT_FALSE(out.failed);
    EXPECT_EQ(out.blocked.size(), 1U);
    EXPECT_EQ(slurp(files[0].path), "old");
    EXPECT_EQ(entries(dir), 1);
}

// As every rename over a file does: the other names of it keep the old text.
TEST(EngineReplaceFiles, AReplacedHardLinkLeavesItsOtherNamesAlone) {
    const TempDir dir;
    const std::vector<ulsp::edit::Replacement> files{{dir.write("a.ts", "old"), "old", "new"}};
    const fs::path other = dir.path() / "other";
    fs::create_hard_link(files[0].path, other);
    EXPECT_EQ(ulsp::edit::replace_files(files).written, 1U);
    EXPECT_EQ(slurp(files[0].path), "new");
    EXPECT_EQ(slurp(other), "old");
    EXPECT_EQ(entries(dir), 2);
}

// The staged file took the rules the original had. Rules changed since are
// newer than the edit, as a newer text is.
TEST(EngineReplaceFiles, AFileWhoseModeIsTightenedLateKeepsItAndIsNotWritten) {
    for (const bool late : {false, true}) {
        const TempDir dir;
        const auto files = three_files(dir);
        fs::permissions(files[1].path, fs::perms{0644});
        bool tightened = false;
        const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
            if (path == files[late ? 1 : 0].path && !std::exchange(tightened, true)) {
                fs::permissions(files[1].path, fs::perms{0600});
            }
        });
        EXPECT_EQ(out.written, 0U);
        ASSERT_EQ(out.blocked.size(), 1U);
        EXPECT_TRUE(out.blocked[0].drifted);
        EXPECT_EQ(slurp(files[0].path), "old");
        EXPECT_EQ(slurp(files[1].path), "old");
        EXPECT_EQ(fs::status(files[1].path).permissions(), fs::perms{0600});
        EXPECT_EQ(entries(dir), 3);
    }
}
#endif

} // namespace
