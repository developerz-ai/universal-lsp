// A move where the disk can do less: give no second name, or rename nothing without replacing what
// is there. The kernel is told to refuse the call, as it does for FAT and for exFAT on macOS. And
// one below a directory that somebody replaces by a link while it is made.
#include "edit_files.hpp"
#include "engine/core/error.hpp"
#include "engine/edit/move_files.hpp"
#include "linux_process.hpp"
#include "stopped_calls.hpp"

#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::edit::FileMove;
using ulsp::edit::move_files;
using ulsp::edit::MoveOutcome;
using ulsp::edit::Replacement;
using ulsp::test::slurp;
using ulsp::test::TempDir;

class EngineBareDisk : public ::testing::Test {
protected:
    void SetUp() override {
        dir_.write("src/till.ts", "export {}\n");
        dir_.write("src/dev.log", "one\n");
        dir_.write("src/art.svg", "<svg/>\n");
        dir_.write("app/main.ts", kUser);
    }

    fs::path at(const std::string& path) const { return dir_.path() / path; }

    FileMove till() const {
        return {at("src/till.ts"), at("lib/till.ts"), "export {}\n", std::nullopt};
    }

    /// Nothing was planned on what is in it.
    FileMove loose(const std::string& name) const {
        return {at("src/" + name), at("lib/" + name), std::nullopt, std::nullopt};
    }

    std::vector<Replacement> user(const std::string& more = {}) const {
        return {{at("app/main.ts"), kUser, "import '../lib/till'\n" + more}};
    }

    void expect_untouched() const {
        EXPECT_EQ(slurp(at("src/till.ts")), "export {}\n");
        EXPECT_EQ(slurp(at("src/dev.log")), "one\n");
        EXPECT_EQ(slurp(at("src/art.svg")), "<svg/>\n");
        EXPECT_EQ(slurp(at("app/main.ts")), kUser);
        EXPECT_FALSE(fs::exists(at("lib")));
        EXPECT_TRUE(ulsp::test::stagings_below(dir_.path()).empty());
    }

    const std::string kUser = "import '../src/till'\n";
    TempDir dir_;
};

// By a step at a time where the kernel has no openat2: the same answers.
TEST_F(EngineBareDisk, ADirectoryThatBecomesALinkLeadsNothingOutside) {
    const TempDir outside;
    for (const auto& move :
         {till(), FileMove{at("src/till.ts"), at("lib/till.ts"), "export {}\n", "export { }\n"}}) {
        const std::vector<FileMove> one{move};
        const auto out = move_files(dir_.path(), one, user(), {}, [&](const fs::path& path) {
            if (path == at("lib/till.ts") && !fs::is_symlink(at("lib"))) {
                fs::rename(at("lib"), at("was-lib"));
                fs::create_directory_symlink(outside.path(), at("lib"));
            }
        });
        EXPECT_FALSE(out.moved);
        EXPECT_FALSE(out.blocked.empty());
        EXPECT_TRUE(fs::is_empty(outside.path()));
        EXPECT_EQ(slurp(at("src/till.ts")), "export {}\n");
        EXPECT_EQ(slurp(at("app/main.ts")), kUser);
        fs::remove(at("lib"));
        fs::remove_all(at("was-lib"));
    }
}

// The whole directory goes elsewhere, with the text that was staged in it, and a link has its name.
TEST_F(EngineBareDisk, AnImporterWhoseDirectoryIsElsewhereByNowIsNotWritten) {
    const TempDir outside;
    const std::vector<FileMove> one{till()};
    const auto out = move_files(dir_.path(), one, user(), {}, [&](const fs::path& path) {
        if (path == at("app/main.ts") && !fs::is_symlink(at("app"))) {
            fs::rename(at("app"), outside.path() / "app");
            fs::create_directory_symlink(outside.path() / "app", at("app"));
        }
    });
    EXPECT_FALSE(out.moved);
    EXPECT_EQ(slurp(outside.path() / "app/main.ts"), kUser);
    EXPECT_EQ(slurp(at("src/till.ts")), "export {}\n");
    EXPECT_FALSE(fs::exists(at("lib")));
}

TEST_F(EngineBareDisk, AnOldFileWhoseDirectoryIsElsewhereByNowStays) {
    const TempDir outside;
    const std::vector<FileMove> one{till()};
    const auto out = move_files(dir_.path(), one, user(), {}, [&](const fs::path& path) {
        if (path == at("app/main.ts")) {
            fs::rename(at("src"), outside.path() / "src");
            fs::create_directory_symlink(outside.path() / "src", at("src"));
        }
    });
    EXPECT_TRUE(out.moved);
    ASSERT_EQ(out.left.size(), 1U);
    EXPECT_EQ(out.left[0].path, at("src/till.ts"));
    EXPECT_EQ(slurp(outside.path() / "src/till.ts"), "export {}\n");
    EXPECT_EQ(slurp(at("lib/till.ts")), "export {}\n");
}

// A file comes to its place by a second name there, and a kill leaves both. Somebody put a save
// beside the one that is staged: it is told, whichever of the two the disk lists first.
TEST_F(EngineBareDisk, ASaveBesideASecondNameIsTold) {
    for (int i = 0; i < 12; ++i) {
        const auto number = std::to_string(i);
        const auto dir = ulsp::test::staging_name('w', kUser, number, "main.ts");
        fs::create_directories(at(dir));
        const auto link = [&] {
            fs::create_hard_link(at("app/main.ts"), at(dir + "/link" + number));
        };
        if (i % 2 == 0) {
            link();
        }
        dir_.write(dir + "/save" + number, "mine");
        if (i % 2 != 0) {
            link();
        }
        fs::rename(at(dir), at("app/" + dir));
        const std::vector<fs::path> one{at("app/" + dir)};
        EXPECT_EQ(ulsp::edit::left_by_stopped(dir_.path(), one), one) << i;
    }
}

#if defined(__linux__)

/// What a disk cannot do.
enum class Lacks : std::uint8_t { links, exclusive_renames, both };

/// What `body` answers in a process of its own, for which `ready` was done; nullopt: it was not.
std::optional<bool> in_a_process(const std::function<bool()>& ready,
                                 const std::function<bool()>& body) {
    constexpr int cannot = 77;
    const auto child = ::fork();
    if (child == 0) {
        ::_exit(!ready() ? cannot : body() ? 0 : 1);
    }
    int status = 0;
    EXPECT_EQ(::waitpid(child, &status, 0), child);
    EXPECT_TRUE(WIFEXITED(status));
    return WEXITSTATUS(status) == cannot ? std::nullopt : std::optional(WEXITSTATUS(status) == 0);
}

/// Runs `body` where the kernel says that the disk cannot do it.
std::optional<bool> where(Lacks lacks, const std::function<bool()>& body) {
    return in_a_process(
        [lacks] {
            return (lacks == Lacks::exclusive_renames || ulsp::test::refuse(SYS_linkat, EPERM)) &&
                   (lacks == Lacks::links || ulsp::test::refuse(SYS_renameat2, EINVAL));
        },
        body);
}

/// Whether it was refused in words that say what to do.
bool is_refused(const MoveOutcome& out, const std::string& problem, const std::string& fix) {
    return !out.moved && out.left.empty() && out.blocked.size() == 1 &&
           out.blocked[0].problem.find(problem) != std::string::npos &&
           out.blocked[0].fix.find(fix) != std::string::npos;
}

#define SKIP_IF_NOT_HAD(answer)                                                                    \
    if (!(answer)) {                                                                               \
        GTEST_SKIP() << "this system refuses no call for a process";                               \
    }

// A look and a plain rename would take what comes between them.
TEST_F(EngineBareDisk, WithNeitherNothingIsMoved) {
    const FileMove changed{at("src/till.ts"), at("lib/till.ts"), "export {}\n", "export { }\n"};
    for (const auto& move : {till(), changed, loose("dev.log")}) {
        const auto refused = where(Lacks::both, [&] {
            const std::vector<FileMove> one{move};
            return is_refused(move_files(dir_.path(), one, user()),
                              "this disk can neither rename a file without replacing another nor "
                              "give it a second name",
                              "git mv");
        });
        SKIP_IF_NOT_HAD(refused);
        EXPECT_TRUE(*refused) << move.from;
        expect_untouched();
    }
}

TEST_F(EngineBareDisk, WithSecondNamesAloneItIsMoved) {
    const auto id = fs::hard_link_count(at("src/dev.log"));
    fs::create_hard_link(at("src/dev.log"), at("other.log"));
    const auto moved = where(Lacks::exclusive_renames, [&] {
        const std::vector<FileMove> two{till(), loose("dev.log")};
        const auto out = move_files(dir_.path(), two, {});
        return out.moved && out.left.empty() && out.copied.empty();
    });
    SKIP_IF_NOT_HAD(moved);
    EXPECT_TRUE(*moved);
    EXPECT_FALSE(fs::exists(at("src/till.ts")));
    EXPECT_EQ(slurp(at("lib/till.ts")), "export {}\n");
    EXPECT_TRUE(fs::equivalent(at("lib/dev.log"), at("other.log")));
    EXPECT_EQ(fs::hard_link_count(at("other.log")), id + 1);
    EXPECT_TRUE(ulsp::test::stagings_below(dir_.path()).empty());
}

// The new file is there before anybody imports it, as everywhere: as a copy.
TEST_F(EngineBareDisk, WithoutSecondNamesTheNewFileComesBeforeItsImporters) {
    const auto moved = where(Lacks::links, [&] {
        bool there = false;
        const std::vector<FileMove> one{till()};
        const auto out = move_files(dir_.path(), one, user(), {}, [&](const fs::path& path) {
            there = there || (path == at("app/main.ts") && fs::exists(at("lib/till.ts")) &&
                              fs::exists(at("src/till.ts")));
        });
        return there && out.moved && out.left.empty() && out.copied.size() == 1;
    });
    SKIP_IF_NOT_HAD(moved);
    EXPECT_TRUE(*moved);
    EXPECT_FALSE(fs::exists(at("src/till.ts")));
    EXPECT_EQ(slurp(at("lib/till.ts")), "export {}\n");
    EXPECT_EQ(slurp(at("app/main.ts")), "import '../lib/till'\n");
}

// Of a log that is written to a copy would be the end; an import of a picture must find one.
TEST_F(EngineBareDisk, WithoutSecondNamesALooseFileIsRenamedOrNotMoved) {
    fs::create_hard_link(at("src/dev.log"), at("other.log"));
    const auto renamed = where(Lacks::links, [&] {
        const std::vector<FileMove> two{loose("dev.log"), till()};
        const auto out = move_files(dir_.path(), two, user());
        return out.moved && out.left.empty() && out.copied.size() == 1;
    });
    SKIP_IF_NOT_HAD(renamed);
    EXPECT_TRUE(*renamed);
    EXPECT_TRUE(fs::equivalent(at("lib/dev.log"), at("other.log")));
    EXPECT_FALSE(fs::exists(at("src/dev.log")));

    fs::remove_all(at("lib"));
    SetUp();
    const auto refused = where(Lacks::links, [&] {
        const std::vector<FileMove> two{till(), loose("art.svg")};
        return is_refused(move_files(dir_.path(), two, user("import '../lib/art.svg'\n")),
                          "app/main.ts may import it",
                          "move src/art.svg to lib/art.svg by hand first");
    });
    EXPECT_EQ(refused, true);
    expect_untouched();

    // Killed before that one is written, it names the old file still, and not by its new name.
    const auto by_another_name = where(Lacks::links, [&] {
        const std::vector<FileMove> one{
            {at("src/art.svg"), at("lib/icon.svg"), std::nullopt, std::nullopt}};
        const std::vector<Replacement> main{
            {at("app/main.ts"), "import '../src/art.svg'\n", "import '../lib/icon.svg'\n"}};
        dir_.write("app/main.ts", main.front().before);
        return is_refused(move_files(dir_.path(), one, main), "app/main.ts may import it",
                          "move src/art.svg to lib/icon.svg by hand first");
    });
    EXPECT_EQ(by_another_name, true);
    EXPECT_EQ(slurp(at("src/art.svg")), "<svg/>\n");
    EXPECT_FALSE(fs::exists(at("lib")));
}

// A later importer cannot be written: what was renamed goes back to where it was.
TEST_F(EngineBareDisk, WhatWasRenamedGoesBack) {
    fs::create_hard_link(at("src/dev.log"), at("other.log"));
    const auto back = where(Lacks::links, [&] {
        const std::vector<FileMove> two{loose("dev.log"), till()};
        const std::vector<Replacement> late{{at("app/main.ts"), "as it was once\n", "x\n"}};
        const auto out = move_files(dir_.path(), two, late);
        return !out.moved && out.left.empty() && out.blocked.size() == 1;
    });
    SKIP_IF_NOT_HAD(back);
    EXPECT_TRUE(*back);
    EXPECT_TRUE(fs::equivalent(at("src/dev.log"), at("other.log")));
    expect_untouched();
}

// Nobody planned to move the link that has the name by then: it goes back, and nothing is moved.
TEST_F(EngineBareDisk, ALinkInThePlaceOfALooseFileIsNotMoved) {
    dir_.write("other.log", "other\n");
    const auto refused = where(Lacks::links, [&] {
        const std::vector<FileMove> one{loose("dev.log")};
        const auto out = move_files(dir_.path(), one, {}, {}, [&](const fs::path& path) {
            if (path == at("lib/dev.log")) {
                fs::remove(at("src/dev.log"));
                fs::create_symlink(at("other.log"), at("src/dev.log"));
            }
        });
        return is_refused(out, "src/dev.log changed on disk since it was read", "the same call");
    });
    SKIP_IF_NOT_HAD(refused);
    EXPECT_TRUE(*refused);
    EXPECT_EQ(fs::read_symlink(at("src/dev.log")), at("other.log"));
    EXPECT_FALSE(fs::exists(at("lib")));
}

// Somebody saved one of their own in the new place, and a later file cannot be moved: theirs stays
// there and is told, for the old place never had it.
TEST_F(EngineBareDisk, WhatSomebodyPutInTheNewPlaceDoesNotGoBack) {
    const auto told = where(Lacks::links, [&] {
        const std::vector<FileMove> two{loose("dev.log"), till()};
        const auto out = move_files(dir_.path(), two, {}, {}, [&](const fs::path& path) {
            if (path == at("lib/till.ts")) {
                dir_.write("mine.log", "mine\n");
                fs::rename(at("mine.log"), at("lib/dev.log"));
                dir_.write("lib/till.ts", "mine\n");
            }
        });
        return !out.moved && out.left.size() == 1 && out.left[0].path == at("lib/dev.log") &&
               out.left[0].why.find("another file by now") != std::string::npos;
    });
    SKIP_IF_NOT_HAD(told);
    EXPECT_TRUE(*told);
    EXPECT_EQ(slurp(at("lib/dev.log")), "mine\n");
    EXPECT_FALSE(fs::exists(at("src/dev.log")));
    EXPECT_EQ(slurp(at("src/till.ts")), "export {}\n");
}

// Of a link the answer says that it is one, and where to edit.
TEST_F(EngineBareDisk, ALinkThatCouldNotBePutBackIsNotReplaced) {
    dir_.write("target.ts", kUser);
    fs::create_symlink("target.ts", at("link.ts"));
    const auto refused = where(Lacks::exclusive_renames, [&] {
        const std::vector<Replacement> files{{at("link.ts"), kUser, "new"}};
        const auto out = ulsp::edit::replace_files(files);
        return out.written == 0 && out.blocked.size() == 1 &&
               out.blocked[0].problem.find("is a symbolic link") != std::string::npos;
    });
    SKIP_IF_NOT_HAD(refused);
    EXPECT_TRUE(*refused);
    EXPECT_EQ(fs::read_symlink(at("link.ts")), "target.ts");
    EXPECT_EQ(slurp(at("target.ts")), kUser);
}

// What is saved between the last look and a rename over it would be lost there, and a file with
// other names could not go back as it was.
TEST_F(EngineBareDisk, WithoutASwapNoFileIsWritten) {
    dir_.write("app/other.ts", kUser);
    fs::create_hard_link(at("app/main.ts"), at("twin.ts"));
    const std::vector<Replacement> files{{at("app/main.ts"), kUser, "new"},
                                         {at("app/other.ts"), kUser, "new"}};
    for (const auto lacks : {Lacks::exclusive_renames, Lacks::both}) {
        const auto refused = where(lacks, [&] {
            const auto out = ulsp::edit::replace_files(files);
            return out.written == 0 && !out.failed && out.blocked.size() == 1 &&
                   out.blocked[0].problem.find("this disk cannot swap two files in one step") !=
                       std::string::npos;
        });
        SKIP_IF_NOT_HAD(refused);
        EXPECT_TRUE(*refused);
        EXPECT_EQ(slurp(at("app/main.ts")), kUser);
        EXPECT_EQ(slurp(at("app/other.ts")), kUser);
        EXPECT_TRUE(fs::equivalent(at("app/main.ts"), at("twin.ts")));
        EXPECT_TRUE(ulsp::test::stagings_below(dir_.path()).empty());
    }
    // Nor is a file moved that one of them would have to follow.
    const auto moved = where(Lacks::exclusive_renames, [&] {
        const std::vector<FileMove> one{till()};
        return is_refused(move_files(dir_.path(), one, user()), "cannot swap two files", "by hand");
    });
    EXPECT_EQ(moved, true);
    expect_untouched();
}

// The importer could not be written, and then nothing could be made beside the new file either. It
// stays, and the same call has to know it for its own: else it is in the way for good.
TEST_F(EngineBareDisk, ANewFileThatCouldNotBeTakenBackIsGoneOnWith) {
    const auto gone_bad = [] { return ulsp::test::refuse(SYS_mkdirat, EIO); };
    SKIP_IF_NOT_HAD(in_a_process(gone_bad, [] { return true; }));
    const std::vector<FileMove> one{
        {at("src/till.ts"), at("lib/till.ts"), "export {}\n", "export { }\n"}};
    const auto stopped = in_a_process(
        [] { return true; },
        [&] {
            const auto out = move_files(dir_.path(), one, user(), {}, [&](const fs::path& path) {
                if (path == at("app/main.ts") && gone_bad()) {
                    throw ulsp::core::IoError("test", "the disk is gone", "none");
                }
            });
            return !out.moved && out.left.size() == 1 && out.left[0].path == at("lib/till.ts");
        });
    EXPECT_EQ(stopped, true);
    EXPECT_EQ(slurp(at("lib/till.ts")), "export { }\n");
    EXPECT_EQ(slurp(at("app/main.ts")), kUser);
    const auto out = move_files(dir_.path(), one, user());
    EXPECT_TRUE(out.moved) << (out.blocked.empty() ? "" : out.blocked[0].problem);
    EXPECT_FALSE(fs::exists(at("src/till.ts")));
    EXPECT_TRUE(ulsp::test::stagings_below(dir_.path()).empty());
}

#endif

} // namespace
#endif
