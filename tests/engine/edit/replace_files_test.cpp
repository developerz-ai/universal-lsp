// edit::replace_files writes several source files as one edit: all of them are
// checked first, and a save made meanwhile by another program is never lost.
#include "edit_files.hpp"
#include "engine/core/error.hpp"
#include "engine/edit/text_edit.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <sched.h>
#include <sys/mount.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::test::entries;
using ulsp::test::slurp;
using ulsp::test::TempDir;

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

/// Saves as most editors do: a new file renamed over the old one.
void save_by_rename(const fs::path& file, const std::string& text) {
    const fs::path fresh = file.string() + ".editor";
    std::ofstream(fresh, std::ios::binary) << text;
    fs::rename(fresh, file);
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
        EXPECT_TRUE(out.blocked.empty());
        EXPECT_EQ(out.written, 1U);
        ASSERT_TRUE(out.failed);
        EXPECT_EQ(out.failed->file, 1U);
        EXPECT_TRUE(out.failed->drifted);
        EXPECT_EQ(slurp(files[0].path), "new");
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
    EXPECT_EQ(out.written, 2U);
    ASSERT_TRUE(out.failed);
    EXPECT_EQ(out.failed->file, 2U);
    EXPECT_TRUE(out.failed->drifted);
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
    std::string problem;
    while (!done) {
        std::string before = slurp(file);
        if (before != "edit") {
            read = std::stoi(before);
        }
        const std::vector<ulsp::edit::Replacement> edit{{file, std::move(before), "edit"}};
        const auto out = ulsp::edit::replace_files(edit);
        if (out.failed && !out.failed->drifted) {
            problem = out.failed->problem;
        }
        ++rounds;
    }
    editor.join();
    EXPECT_EQ(lost, 0);
    EXPECT_EQ(problem, "");
    EXPECT_EQ(entries(dir), 1);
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
        std::ofstream(target) << "old";
        const std::vector<ulsp::edit::Replacement> files{{file, "old", "new"}};
        const auto out =
            ulsp::edit::replace_files(files, [&, saved = false](const fs::path&) mutable {
                if (!std::exchange(saved, true)) {
                    std::ofstream(target) << "saved by an editor";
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

// The check itself can fail, and the files written before it are still named.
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
    EXPECT_EQ(out.written, 1U);
    ASSERT_TRUE(out.failed);
    EXPECT_EQ(out.failed->file, 1U);
    EXPECT_FALSE(out.failed->drifted);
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

/// The directory `file` is staged in.
fs::path staged_beside(const fs::path& file) {
    for (const auto& entry : fs::directory_iterator(file.parent_path())) {
        if (entry.path().filename().string().starts_with(".ulsp-tmp-") &&
            fs::exists(entry.path() / file.filename())) {
            return entry.path();
        }
    }
    return {};
}

// Once a file is replaced its staging name is free again, for anyone.
TEST(EngineReplaceFiles, AFileMadeUnderAUsedStagingNameIsLeftAlone) {
    const TempDir dir;
    const auto files = three_files(dir);
    fs::path staged;
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (path == files[0].path) {
            staged = staged_beside(path);
        } else if (path == files[1].path) {
            EXPECT_FALSE(fs::exists(staged)) << "the old file is gone once it is replaced";
            std::ofstream(staged) << "theirs";
        }
    });
    EXPECT_EQ(out.written, 3U);
    ASSERT_FALSE(staged.empty());
    EXPECT_EQ(slurp(staged), "theirs");
}

// In a directory others may write, anyone can put their own in the place of a
// staging directory. It is neither published nor removed.
TEST(EngineReplaceFiles, AStagingDirectorySomebodyReplacedIsNeitherPublishedNorRemoved) {
    const TempDir dir;
    fs::permissions(dir.path(), fs::perms::all);
    const auto files = three_files(dir);
    fs::path staged;
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (path == files[0].path) {
            staged = staged_beside(files[1].path);
            EXPECT_EQ(fs::status(staged).permissions(), fs::perms::owner_all);
            fs::rename(staged, dir.path() / "moved");
            fs::create_directory(staged);
            fs::permissions(staged, fs::perms::owner_all);
            std::ofstream(staged / "b.ts") << "theirs";
        }
    });
    EXPECT_EQ(out.written, 1U);
    ASSERT_TRUE(out.failed);
    EXPECT_EQ(out.failed->file, 1U);
    EXPECT_EQ(slurp(files[1].path), "old");
    EXPECT_EQ(slurp(staged / "b.ts"), "theirs");
    EXPECT_EQ(entries(dir), 5) << "the three files, their directory, and the one they moved";
}

// The staged file took the rules the original had. Rules changed since are
// newer than the edit, as a newer text is.
TEST(EngineReplaceFiles, AFileWhoseModeIsTightenedLateKeepsItAndIsNotWritten) {
    for (const bool late : {false, true}) {
        const TempDir dir;
        const auto files = three_files(dir);
        fs::permissions(files[1].path, fs::perms{0644});
        const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
            if (path == files[late ? 1 : 0].path) {
                fs::permissions(files[1].path, fs::perms{0600});
            }
        });
        EXPECT_EQ(out.written, 1U);
        ASSERT_TRUE(out.failed);
        EXPECT_TRUE(out.failed->drifted);
        EXPECT_EQ(slurp(files[1].path), "old");
        EXPECT_EQ(fs::status(files[1].path).permissions(), fs::perms{0600});
        EXPECT_EQ(entries(dir), 3);
    }
}

TEST(EngineReplaceFiles, AProgramThatNeverStopsSavingLosesNothing) {
    const TempDir dir;
    const std::vector<ulsp::edit::Replacement> files{{dir.write("a.ts", "old"), "old", "new"}};
    int saves = 0;
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        ASSERT_LT(saves, 100) << "it must give up";
        save_by_rename(path, std::to_string(++saves));
    });
    EXPECT_EQ(saves, 4) << "the edit, and three times putting back";
    EXPECT_EQ(out.written, 0U);
    ASSERT_TRUE(out.failed);
    EXPECT_FALSE(out.failed->drifted);
    const auto kept = staged_beside(files[0].path);
    ASSERT_FALSE(kept.empty());
    EXPECT_NE(out.failed->problem.find((kept / "a.ts").string()), std::string::npos)
        << out.failed->problem;
    EXPECT_EQ(slurp(kept / "a.ts"), "4") << "the last save that was displaced";
    EXPECT_EQ(slurp(files[0].path), "3");
}

// An edit may touch more files than a process may have open.
TEST(EngineReplaceFiles, StagedFilesHoldNoDescriptors) {
    const TempDir dir;
    std::vector<ulsp::edit::Replacement> files;
    for (int i = 0; i < 100; ++i) {
        files.push_back({dir.write("f" + std::to_string(i), "old"), "old", "new"});
    }
    const int next = ::dup(0);
    ASSERT_GE(next, 0);
    ::close(next);
    rlimit before{};
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &before), 0);
    const rlimit few{static_cast<rlim_t>(next) + 10, before.rlim_max};
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &few), 0);
    const auto out = ulsp::edit::replace_files(files);
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &before), 0);
    EXPECT_EQ(out.written, files.size());
}

/// Runs `body` in a child process; its exit status, which `body` may choose.
template <class F>
int in_child(F&& body) {
    const auto child = ::fork();
    if (child == 0) {
        ::_exit(body());
    }
    int status = 0;
    EXPECT_EQ(::waitpid(child, &status, 0), child);
    EXPECT_TRUE(WIFEXITED(status));
    return WEXITSTATUS(status);
}

TEST(EngineReplaceFiles, AKilledEditLeavesWholeFilesAndARecognisableDirectory) {
    const TempDir dir;
    const auto files = three_files(dir);
    EXPECT_EQ(in_child([&] {
                  (void)ulsp::edit::replace_files(files, [&](const fs::path& path) {
                      if (path == files[1].path) {
                          ::_exit(7);
                      }
                  });
                  return 0;
              }),
              7);
    EXPECT_EQ(slurp(files[0].path), "new");
    EXPECT_EQ(slurp(files[1].path), "old");
    EXPECT_FALSE(staged_beside(files[1].path).empty());
    const std::vector<ulsp::edit::Replacement> again{files[1], files[2]};
    EXPECT_EQ(ulsp::edit::replace_files(again).written, 2U);
    EXPECT_EQ(entries(dir), 5) << "the three files, and the two directories the crash left";
}
#endif

#if defined(__linux__)
// A container mounts single files. Such a file can be read and written, but no
// name can be moved over it.
TEST(EngineReplaceFiles, AMountedFileRefusesTheWholeEdit) {
    const TempDir dir;
    const auto files = three_files(dir);
    const auto source = dir.write("source", "old");
    constexpr int no_mounts = 77;
    const int status = in_child([&] {
        if (::unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0 ||
            ::mount(source.c_str(), files[1].path.c_str(), nullptr, MS_BIND, nullptr) != 0) {
            return no_mounts;
        }
        const auto out = ulsp::edit::replace_files(files);
        return out.written == 0 && !out.failed && out.blocked.size() == 1 &&
                       out.blocked[0].file == 1 && !out.blocked[0].drifted
                   ? 0
                   : 1;
    });
    if (status == no_mounts) {
        GTEST_SKIP() << "this system lets no user mount in a namespace of their own";
    }
    EXPECT_EQ(status, 0);
    EXPECT_EQ(slurp(files[0].path), "old");
    EXPECT_EQ(slurp(files[2].path), "old");
    EXPECT_EQ(slurp(source), "old");
    EXPECT_EQ(entries(dir), 4);
}
#endif

} // namespace
