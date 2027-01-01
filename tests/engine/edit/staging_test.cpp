// The staging directory of an edit (engine/src/edit/staged_file_posix.hpp): what
// others do to it, what a crash leaves of it, and what it costs.
#include "edit/staged_file_posix.hpp"
#include "edit_files.hpp"
#include "engine/edit/text_edit.hpp"
#include "linux_process.hpp"

#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <sched.h>
#include <sys/mount.h>
#include <sys/syscall.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::test::entries;
using ulsp::test::save_by_rename;
using ulsp::test::slurp;
using ulsp::test::staged_beside;
using ulsp::test::stopped_by;
using ulsp::test::TempDir;
using ulsp::test::three_files;

// The old file is what goes back when a later one cannot be replaced. Once all are, no name of the
// staging is taken any more.
TEST(EngineStaging, AnOldFileIsStagedUntilTheLastOneIsReplaced) {
    const TempDir dir;
    const auto files = three_files(dir);
    fs::path staged;
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (path == files[0].path) {
            staged = staged_beside(path);
            EXPECT_EQ(slurp(staged / "a.ts"), "new");
        } else {
            EXPECT_EQ(slurp(staged / "a.ts"), "old");
        }
    });
    EXPECT_EQ(out.written, 3U);
    EXPECT_EQ(entries(dir), 3);
}

// In a directory others may write, anyone can put their own in the place of a
// staging directory. It is neither published nor removed.
TEST(EngineStaging, AStagingDirectorySomebodyReplacedIsNeitherPublishedNorRemoved) {
    const TempDir dir;
    fs::permissions(dir.path(), fs::perms::all);
    const auto files = three_files(dir);
    fs::path staged;
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (path == files[0].path && staged.empty()) { // and not again when that one goes back
            staged = staged_beside(files[1].path);
            EXPECT_EQ(fs::status(staged).permissions(), fs::perms::owner_all);
            fs::rename(staged, dir.path() / "moved");
            fs::create_directory(staged);
            fs::permissions(staged, fs::perms::owner_all);
            std::ofstream(staged / "b.ts", std::ios::binary) << "theirs";
        }
    });
    EXPECT_EQ(out.written, 0U);
    ASSERT_EQ(out.blocked.size(), 1U);
    EXPECT_EQ(out.blocked[0].file, 1U);
    EXPECT_EQ(slurp(files[0].path), "old");
    EXPECT_EQ(slurp(files[1].path), "old");
    EXPECT_EQ(slurp(staged / "b.ts"), "theirs");
    EXPECT_EQ(entries(dir), 5) << "the three files, their directory, and the one they moved";
}

// Another program puts a file of its own into each staging directory it sees.
// The edit may fail for it, but never removes it.
TEST(EngineStaging, AFileAnotherProgramMadeInAStagingDirectoryIsNotRemoved) {
    const TempDir dir;
    const auto file = dir.write("a.ts", "old");
    std::atomic<bool> done{false};
    std::vector<fs::path> theirs;
    std::thread other([&] {
        while (!done) {
            std::error_code ec;
            for (fs::directory_iterator it(dir.path(), ec), end; !ec && it != end;
                 it.increment(ec)) {
                const auto path = it->path() / "a.ts";
                const int made =
                    ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
                if (made >= 0) {
                    ::close(made);
                    theirs.push_back(path);
                }
            }
        }
    });
    for (int i = 0; i < 300; ++i) {
        const std::vector<ulsp::edit::Replacement> edit{{file, slurp(file), std::to_string(i)}};
        (void)ulsp::edit::replace_files(edit);
    }
    done = true;
    other.join();
    for (const auto& path : theirs) {
        EXPECT_TRUE(fs::exists(path)) << path;
    }
    RecordProperty("theirs", std::to_string(theirs.size()));
}

// Of two saves the one that came last stays, however old its write time says it
// is, and the other is kept: also when the last one was written into the first,
// put back meanwhile. Its size or its write time tells that; with neither
// changed nothing does, and both are still there.
TEST(EngineStaging, OfTwoSavesTheNewerStaysAndTheOlderIsKept) {
    enum class First { untouched, written, grown_and_set_back, written_and_set_back };
    for (const auto first : {First::untouched, First::written, First::grown_and_set_back,
                             First::written_and_set_back}) {
        const bool seen = first == First::written || first == First::grown_and_set_back;
        const std::string again =
            first == First::grown_and_set_back ? "a longer save" : "SAVE AGAIN";
        const TempDir dir;
        const std::vector<ulsp::edit::Replacement> files{{dir.write("a.ts", "old"), "old", "new"}};
        int calls = 0;
        const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
            ++calls;
            if (calls == 1) {
                save_by_rename(path, "first save");
            } else if (calls == 2) {
                save_by_rename(path, "new");
                fs::last_write_time(path, fs::last_write_time(path) - std::chrono::minutes(1));
            } else if (calls == 3 && first != First::untouched) {
                const auto before = fs::last_write_time(path);
                std::ofstream(path, std::ios::binary) << again;
                fs::last_write_time(path,
                                    before + std::chrono::minutes(first == First::written ? 1 : 0));
            }
        });
        EXPECT_EQ(calls, seen ? 4 : 3);
        const auto* stopped = stopped_by(out);
        ASSERT_NE(stopped, nullptr);
        const auto kept = staged_beside(files[0].path) / "a.ts";
        EXPECT_NE(stopped->problem.find(kept.string()), std::string::npos) << stopped->problem;
        const std::string other = first == First::untouched ? "first save" : again;
        EXPECT_EQ(slurp(files[0].path), seen ? other : "new");
        EXPECT_EQ(slurp(kept), seen ? "new" : other);
    }
}

// The edit's own file is in place for a moment. A new mode is no newer text: the
// save goes back. A new text is one, and stays. Neither file is removed.
TEST(EngineStaging, TheEditsFileChangedWhileASaveIsPutBackIsNotRemoved) {
    for (const bool written : {false, true}) {
        const TempDir dir;
        const std::vector<ulsp::edit::Replacement> files{{dir.write("a.ts", "old"), "old", "new"}};
        fs::permissions(files[0].path, fs::perms{0644}); // whatever the umask
        int calls = 0;
        const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
            if (++calls == 1) {
                save_by_rename(path, "first save");
            } else if (calls == 2 && written) {
                std::ofstream(path, std::ios::binary) << "second save";
            } else if (calls == 2) {
                fs::permissions(path, fs::perms{0600});
            }
        });
        EXPECT_EQ(calls, written ? 3 : 2);
        EXPECT_EQ(slurp(files[0].path), written ? "second save" : "first save");
        const auto* stopped = stopped_by(out);
        ASSERT_NE(stopped, nullptr);
        const auto kept = staged_beside(files[0].path) / "a.ts";
        EXPECT_NE(stopped->problem.find(kept.string()), std::string::npos) << stopped->problem;
        EXPECT_EQ(slurp(kept), written ? "first save" : "new");
        if (!written) {
            EXPECT_EQ(fs::status(kept).permissions(), fs::perms{0600});
        }
    }
}

#if defined(__linux__)
// Or a program has opened it there, to write to it later: then it is no more ours to remove.
TEST(EngineStaging, TheEditsFileThatAProgramOpenedWhileASaveIsPutBackIsKept) {
    const TempDir dir;
    const std::vector<ulsp::edit::Replacement> files{{dir.write("a.ts", "old"), "old", "new"}};
    std::ofstream program(files[0].path, std::ios::app | std::ios::binary);
    if (!ulsp::edit::detail::is_open_for_writing(files[0].path)) {
        GTEST_SKIP() << "this disk does not tell who has a file open";
    }
    program.close();
    int calls = 0;
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        if (++calls == 1) {
            save_by_rename(path, "a save");
        } else if (calls == 2) {
            program.open(path, std::ios::app | std::ios::binary);
        }
    });
    program << ", and more" << std::flush;
    EXPECT_EQ(calls, 2);
    EXPECT_EQ(slurp(files[0].path), "a save");
    const auto* stopped = stopped_by(out);
    ASSERT_NE(stopped, nullptr);
    EXPECT_EQ(slurp(ulsp::test::kept_copy(stopped->problem)), "new, and more") << stopped->problem;
}
#endif

TEST(EngineStaging, AProgramThatNeverStopsSavingLosesNothing) {
    const TempDir dir;
    const std::vector<ulsp::edit::Replacement> files{{dir.write("a.ts", "old"), "old", "new"}};
    int saves = 0;
    const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
        ASSERT_LT(saves, 100) << "it must give up";
        save_by_rename(path, std::to_string(++saves));
    });
    EXPECT_EQ(saves, 4) << "the edit, and three times putting back";
    EXPECT_TRUE(out.failed) << "what is there may be made from the new text";
    EXPECT_EQ(out.written, 1U);
    const auto* stopped = stopped_by(out);
    ASSERT_NE(stopped, nullptr);
    EXPECT_FALSE(stopped->drifted);
    const auto kept = staged_beside(files[0].path);
    ASSERT_FALSE(kept.empty());
    EXPECT_NE(stopped->problem.find((kept / "a.ts").string()), std::string::npos)
        << stopped->problem;
    // The last swap put back the third save and took out the fourth: putting that
    // one back would be a fourth round, with a fifth save to come.
    EXPECT_EQ(slurp(files[0].path), "3");
    EXPECT_EQ(slurp(kept / "a.ts"), "4");
}

// An edit may touch more files than a process may have open.
TEST(EngineStaging, StagedFilesHoldNoDescriptors) {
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

TEST(EngineStaging, AKilledEditLeavesWholeFilesAndARecognisableDirectory) {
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
    EXPECT_EQ(slurp(staged_beside(files[0].path) / "a.ts"), "old");
    const std::vector<ulsp::edit::Replacement> again{files[1], files[2]};
    EXPECT_EQ(ulsp::edit::replace_files(again).written, 2U);
    EXPECT_EQ(entries(dir), 6) << "the three files, and the three directories the crash left";
}

#if defined(__linux__)
// Where the kernel has no such rename, what is staged comes to its place by a second name. A name
// that everybody sees does not: whoever saves by a rename in between would lose that save.
TEST(EngineStaging, ANameThatEverybodySeesIsRenamedInOneStepOrNotAtAll) {
    namespace detail = ulsp::edit::detail;
    const TempDir dir;
    const auto old_name = dir.write("a.log", "old");
    const auto new_name = dir.path() / "b.log";
    constexpr int cannot_refuse = 77;
    const int status = in_child([&] {
        if (!ulsp::test::refuse(SYS_renameat2, EINVAL)) {
            return cannot_refuse;
        }
        if (detail::rename_new(dir.path(), old_name, new_name) != std::errc::not_supported ||
            fs::exists(new_name)) {
            return 1;
        }
        return detail::move_new(dir.path(), old_name, new_name) ? 2 : 0;
    });
    if (status == cannot_refuse) {
        GTEST_SKIP() << "this system refuses no call for a process";
    }
    EXPECT_EQ(status, 0) << "1: a public name, 2: a staged one";
    EXPECT_FALSE(fs::exists(old_name));
    EXPECT_EQ(slurp(new_name), "old");
}

/// How many bytes this process has read so far; 0 when the system does not say.
std::uint64_t bytes_read() {
    std::ifstream io("/proc/self/io");
    std::string label;
    std::uint64_t count = 0;
    return io >> label >> count && label == "rchar:" ? count : 0;
}

// A generator may still be appending to the file that a swap took out.
TEST(EngineStaging, AFileThatGrewIsNotReadToItsEnd) {
    const TempDir dir;
    const std::vector<ulsp::edit::Replacement> files{{dir.write("a.ts", "old"), "old", "new"}};
    constexpr std::uintmax_t grown = std::uintmax_t{256} << 20U;
    const int status = in_child([&] {
        rusage before{};
        rusage after{};
        ::getrusage(RUSAGE_SELF, &before);
        const auto read_before = bytes_read();
        bool saved = false;
        const auto out = ulsp::edit::replace_files(files, [&](const fs::path& path) {
            if (!std::exchange(saved, true)) {
                fs::resize_file(path, grown);
            }
        });
        ::getrusage(RUSAGE_SELF, &after);
        if (bytes_read() - read_before > std::uint64_t{1} << 20U) {
            return 3;
        }
        return out.blocked.size() != 1 ? 1 : after.ru_maxrss - before.ru_maxrss > 64 * 1024 ? 2 : 0;
    });
    EXPECT_EQ(status, 0) << "1: not reported, 2: held in memory, 3: read on";
    EXPECT_EQ(fs::file_size(files[0].path), grown);
}

// A container mounts single files. Such a file can be read and written, but no
// name can be moved over it.
TEST(EngineStaging, AMountedFileRefusesTheWholeEdit) {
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
#endif
