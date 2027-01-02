// What `rename` of a path does to the disk where two paths are one file or say the same, and to
// what is no file of code: whatever it answers, each text is there as often as before
// (FileMoves::move counts). Where a call was stopped: mcp_move_stopped_test.cpp.
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#else
#include "engine/core/handles.hpp"
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::test::slurp;

constexpr auto kApply = R"(,"apply":true)";

class EngineMcpMoveDisk : public ulsp::test::FileMoves {
protected:
    void begin(std::map<std::string, std::string> files) {
        files_ = std::move(files);
        write_only(files_);
        start();
    }

    /// Asked to write or not, it answers `told`, and every file is where it was.
    void refuses(const std::string& from, const std::string& to, const std::string& told) {
        for (const std::string more : {"", kApply}) {
            const auto r = move(from, to, more);
            EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
            EXPECT_NE(r.text.find(told), std::string::npos) << r.text;
            expect_all(files_, r.text);
        }
    }

    bool there(const std::string& path) const {
        return fs::exists(fs::symlink_status(repo() / path));
    }

    /// The names in `dir` as the disk has them, whatever others it takes for them.
    std::vector<std::string> names(const std::string& dir) const {
        std::vector<std::string> out;
        for (const auto& each : fs::directory_iterator(repo() / dir)) {
            const auto name = each.path().filename().u8string();
            out.emplace_back(name.begin(), name.end());
        }
        std::ranges::sort(out);
        return out;
    }

    std::map<std::string, std::string> files_;
};

const std::map<std::string, std::string> kTill{
    {"src/till.ts", "export const till = 1;\n"},
    {"src/main.ts", "import { till } from \"./till\";\nconsole.log(till);\n"}};

#if !defined(_WIN32)

// The new path is the old file by another name. To take that for "done by an earlier call" is to
// remove the only one there is.
TEST_F(EngineMcpMoveDisk, ADirectoryThatALinkLeadsTo) {
    begin(kTill);
    fs::create_directory_symlink("src", repo() / "lib");
    refuses("src", "./lib", "lib is a symbolic link, which leads elsewhere");
}

TEST_F(EngineMcpMoveDisk, AFileThatALinkLeadsTo) {
    begin(kTill);
    fs::create_directory_symlink("src", repo() / "link");
    refuses("src/till.ts", "link/till.ts", "link is a symbolic link, which leads elsewhere");
}

TEST_F(EngineMcpMoveDisk, ADirectoryBelowALink) {
    begin({{"app/core/till.py", "till = 1\n"},
           {"app/core/notes.txt", "the only copy\n"},
           {"app/main.py", "x = 1\n"}});
    fs::create_directory_symlink("app", repo() / "shared");
    refuses("app/core", "shared/core", "shared is a symbolic link, which leads elsewhere");
}

TEST_F(EngineMcpMoveDisk, AnEmptyDirectoryThatCannotGo) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root removes any";
    }
    begin({{"top/desk/till.ts", "export {};\n"}, {"main.ts", "import './top/desk/till';\n"}});
    fs::permissions(repo() / "top", fs::perms::owner_read | fs::perms::owner_exec);
    const auto r = move("top/desk", "lib/desk", kApply);
    fs::permissions(repo() / "top", fs::perms::owner_all);
    EXPECT_NE(r.text.find("still there (1):\n- top/desk  it is empty, and cannot be removed"),
              std::string::npos)
        << r.text;
}

// The new file came, who imports it was written, and the old one stayed for everybody to edit.
TEST_F(EngineMcpMoveDisk, AFileThatCannotLeaveItsDirectory) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root takes a file out of any";
    }
    begin({{"src/till.ts", "export const till = 1;\n"},
           {"src/deep/a.ts", "export {};\n"},
           {"src/main.ts", "import { till } from \"./till\";\n"}});
    fs::permissions(repo() / "src/deep", fs::perms::owner_read | fs::perms::owner_exec);
    refuses("src", "./lib", "src/deep/a.ts cannot be taken out of its directory: ");
    fs::permissions(repo() / "src/deep", fs::perms::owner_all);
    fs::permissions(repo() / "src", fs::perms::owner_read | fs::perms::owner_exec);
    refuses("src/till.ts", "lib/till.ts", "src/till.ts cannot be taken out of its directory: ");
    EXPECT_FALSE(there("lib"));
    fs::permissions(repo() / "src", fs::perms::owner_all);
    EXPECT_TRUE(move("src/till.ts", "lib/till.ts", kApply).text.starts_with("status: applied\n"));
}

TEST_F(EngineMcpMoveDisk, WhoMayReadADirectoryStays) {
    write_only({{"src/open/a.ts", "export const a = 1\n"}, {"src/secret/k.txt", "k"}});
    fs::create_directories(repo() / "src/empty/inner");
    fs::permissions(repo() / "src/secret", fs::perms::owner_all);
    fs::permissions(repo() / "src/empty", fs::perms::owner_all | fs::perms::group_all);
    start();
    const auto r = move("src", "./lib", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(fs::status(repo() / "lib/secret").permissions(), fs::perms::owner_all);
    ASSERT_TRUE(fs::is_directory(repo() / "lib/empty/inner"));
    EXPECT_EQ(fs::status(repo() / "lib/empty").permissions(),
              fs::perms::owner_all | fs::perms::group_all);
    EXPECT_FALSE(there("src"));
}

// No index has the header that the compiler takes for `<till.h>` of a.c, and after the move would
// take for `<bell.h>`.
TEST_F(EngineMcpMoveDisk, AHeaderThatACompilerFindsOutsideOfTheWorkspaceFirst) {
    const auto sdk = repo().parent_path() / "sdk";
    for (const char* name : {"till.h", "bell.h"}) {
        ulsp::test::spit(sdk / name, "int far_open(void);\n");
    }
    begin({{"compile_commands.json", R"([{"file":"a.c","command":"cc -I../sdk -Iinc -c a.c"},)"
                                     R"({"file":"b.c","command":"cc -Iinc -I../sdk -c b.c"}])"},
           {"inc/till.h", "int till_open(void);\n"},
           {"inc/lamp.h", "int lit(void);\n"},
           {"a.c", "#include <till.h>\n#include <lamp.h>\n"},
           {"b.c", "#include <till.h>\n"}});
    const auto till = move("inc/till.h", "inc/desk.h");
    EXPECT_NE(till.text.find("- a.c:1  #include <till.h>\n  a compiler finds "), std::string::npos)
        << till.text;
    EXPECT_EQ(till.text.find("- b.c:1  #include <till.h>\n  a compiler finds "), std::string::npos)
        << till.text;
    const auto lamp = move("inc/lamp.h", "inc/bell.h");
    EXPECT_NE(lamp.text.find("- a.c:2  #include <lamp.h>\n  no path that leads to inc/bell.h"),
              std::string::npos)
        << lamp.text;
}

// Who opens it by the link finds nothing after the move.
TEST_F(EngineMcpMoveDisk, ALinkThatLeadsToWhatMovesIsTold) {
    begin(kTill);
    fs::create_directories(repo() / "pkg");
    fs::create_symlink("../src/till.ts", repo() / "pkg/till.ts");
    fs::create_symlink("missing/../../src/till.ts", repo() / "pkg/broken.ts");
    fs::create_directory_symlink("src", repo() / "elsewhere"); // leads to what stays
    const auto r = move("src/till.ts", "lib/till.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(r.text.find("- pkg/till.ts  a symbolic link to ../src/till.ts\n"), std::string::npos)
        << r.text;
    EXPECT_EQ(r.text.find("- elsewhere"), std::string::npos) << r.text;
    EXPECT_EQ(r.text.find("- pkg/broken.ts"), std::string::npos) << "it leads nowhere\n" << r.text;
}

#endif

// As a call leaves it that was killed: with both names, of which the old one goes.
TEST_F(EngineMcpMoveDisk, AHardLink) {
    begin(kTill);
    fs::create_directories(repo() / "lib");
    fs::create_hard_link(repo() / "src/till.ts", repo() / "lib/till.ts");
    const auto r = move("src/till.ts", "lib/till.ts", kApply, 1);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_FALSE(there("src/till.ts")) << r.text;
    EXPECT_EQ(slurp(repo() / "lib/till.ts"), files_.at("src/till.ts"));
}

// The two are one file, and the new one has to say something else: neither text is right for both.
TEST_F(EngineMcpMoveDisk, AHardLinkWhoseTextChanges) {
    begin({{"src/till.ts", "import './log';\n"}, {"src/log.ts", "export {};\n"}});
    fs::create_directories(repo() / "lib");
    fs::create_hard_link(repo() / "src/till.ts", repo() / "lib/till.ts");
    files_["lib/till.ts"] = files_.at("src/till.ts");
    refuses("src/till.ts", "lib/till.ts", "lib/till.ts and src/till.ts are one file");
}

// So Windows leaves a file that a process had open: with both names. The one that is left is in no
// index, and nothing else is in its directory.
TEST_F(EngineMcpMoveDisk, AFileThatWasHeldGoesWithTheNextCall) {
    begin({{"lib/a/x.ts", "export const x = 1\n"}, {"lib/a/dev.log", "one\n"}});
    fs::create_directories(repo() / "src/a");
    fs::create_hard_link(repo() / "lib/a/dev.log", repo() / "src/a/dev.log");
    const auto r = move("src/a", "lib/a", kApply, 1);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_FALSE(there("src/a")) << r.text;
    expect_all(files_, r.text);
}

// `src/a/a/x.ts` goes where `src/a/x.ts` is, which goes too, and says the same.
TEST_F(EngineMcpMoveDisk, ADirectoryIntoTheOneItIsIn) {
    begin({{"src/a/x.ts", "export const a = 1\n"},
           {"src/a/a/x.ts", "export const a = 1\n"},
           {"src/b.ts", "export const b = 1\n"}});
    refuses("src/a", "./src", "src/a/x.ts is to be moved itself");
}

// One entry of the directory where the disk takes both spellings for it, and another elsewhere.
TEST_F(EngineMcpMoveDisk, AnotherSpellingOfADirectory) {
    begin({{"src/App/x.ts", "export const till = 1;\n"},
           {"src/App/deep/y.ts", "import '../x'\n"},
           {"src/main.ts", "import { till } from \"./App/x\";\n"}});
    const auto r = move("src/App", "src/app", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(names("src"), (std::vector<std::string>{"app", "main.ts"})) << r.text;
    EXPECT_EQ(names("src/app"), (std::vector<std::string>{"deep", "x.ts"})) << r.text;
    EXPECT_EQ(slurp(repo() / "src/main.ts"), "import { till } from \"./app/x\";\n");
}

TEST_F(EngineMcpMoveDisk, AnotherSpellingThatIsNoAscii) {
    begin({{"src/\xC3\x89t\xC3\xA9.ts", "export const a = 1\n"}});
    const auto r = move("src/\xC3\x89t\xC3\xA9.ts", "src/\xC3\xA9t\xC3\xA9.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(names("src"), (std::vector<std::string>{"\xC3\xA9t\xC3\xA9.ts"})) << r.text;
}

// Both hold a `same.ts` of one text, and an empty `none.ts`: two files each, of which nobody but
// their owner knows the one that is wanted. They are told at once, and what does not meet goes in.
TEST_F(EngineMcpMoveDisk, ADirectoryOntoOneThatIsThere) {
    begin({{"src/a/x.ts", "export const x = 1\n"},
           {"src/a/none.ts", ""},
           {"src/a/same.ts", "export {}\n"},
           {"src/b/y.ts", "export const y = 1\n"},
           {"src/b/none.ts", ""},
           {"src/b/same.ts", "export {}\n"}});
    refuses("src/a", "src/b",
            "src/b/none.ts is there already, with the text that was to go there, and nothing is "
            "overwritten");
    refuses("src/a", "src/b", "in the way too (1):\n- src/b/same.ts is there already");
    for (const std::string gone : {"src/a/none.ts", "src/b/same.ts"}) {
        fs::remove(repo() / gone);
    }
    settle_disk();
    const std::string merged =
        "\nsrc/b/ was there before: what is in it stays, beside what comes\n";
    const auto preview = move("src/a", "src/b");
    EXPECT_NE(preview.text.find(merged), std::string::npos) << preview.text;
    const auto r = move("src/a", "src/b", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(r.text.find(merged), std::string::npos) << r.text;
    EXPECT_EQ(names("src/b"), (std::vector<std::string>{"none.ts", "same.ts", "x.ts", "y.ts"}))
        << r.text;
}

// The mode of a script is a part of it, and so are its other names.
TEST_F(EngineMcpMoveDisk, AFileOfTheSameTextIsAnotherFile) {
    begin(kTill);
    write_all({{"lib/till.ts", files_.at("src/till.ts")}});
    fs::permissions(repo() / "src/till.ts", fs::perms::owner_all);
    files_["lib/till.ts"] = files_.at("src/till.ts");
    settle_disk();
    refuses("src/till.ts", "lib/till.ts", "lib/till.ts is there already, with the text that was");
}

// A preview is agreed to, and then somebody puts one more file there.
TEST_F(EngineMcpMoveDisk, AFileThatComesAfterThePreviewIsAnotherMove) {
    begin({{"src/a/x.ts", "export const x = 1\n"}});
    EXPECT_TRUE(move("src/a", "lib/a").text.starts_with("status: preview\n"));
    write_all({{"src/a/notes.txt", "mine\n"}}); // which no index has
    const auto r = move("src/a", "lib/a", kApply);
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("the project changed since the preview"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("2 files moved"), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "src/a/notes.txt"), "mine\n");
    const auto again = move("src/a", "lib/a", kApply);
    EXPECT_TRUE(again.text.starts_with("status: applied\n")) << again.text;
    EXPECT_EQ(slurp(repo() / "lib/a/notes.txt"), "mine\n");
}

// An empty one goes too, and one that is there by now is filled and not made.
TEST_F(EngineMcpMoveDisk, ADirectoryThatComesAfterThePreviewIsAnotherMove) {
    begin({{"src/a/x.ts", "export const x = 1\n"}});
    for (const std::string made : {"src/a/empty", "lib/a"}) {
        EXPECT_TRUE(move("src/a", "lib/a").text.starts_with("status: preview\n")) << made;
        fs::create_directories(repo() / made);
        const auto r = move("src/a", "lib/a", kApply);
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find("the project changed since the preview"), std::string::npos)
            << r.text;
    }
    const auto again = move("src/a", "lib/a", kApply);
    EXPECT_TRUE(again.text.starts_with("status: applied\n")) << again.text;
    EXPECT_TRUE(fs::is_directory(repo() / "lib/a/empty"));
}

#if defined(__linux__)
// Where the disk has both, `App` is no other spelling of `app`.
TEST_F(EngineMcpMoveDisk, ADirectoryThatDiffersInItsCaseAlone) {
    begin({{"app/x.ts", "export const x = 1\n"}});
    fs::create_directories(repo() / "App/deep");
    const auto r = move("./App", "./desk", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_TRUE(there("desk/deep"));
    EXPECT_FALSE(there("App"));
    expect_all(files_, r.text);
}
#endif

// A log, a database: nothing is planned on what is in it, so a write to it stops nothing.
TEST_F(EngineMcpMoveDisk, AFileThatAProcessWritesTo) {
    begin({{"src/a/x.ts", "export const x = 1\n"}, {"src/a/dev.log", "one\n"}});
#if defined(_WIN32) // which lets nobody take a name of a file that is open so
    const auto old = repo() / "src/a/dev.log";
    const auto now = repo() / "lib/a/dev.log";
    const auto witness = repo() / "identity.log";
    fs::create_hard_link(old, witness);
    auto process = ulsp::core::own_handle(::CreateFileW(old.c_str(), FILE_APPEND_DATA,
                                                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                                        OPEN_EXISTING, 0, nullptr));
    ASSERT_TRUE(process);
    const auto r = call("rename", to_move("src/a", "lib/a", kApply));
    EXPECT_TRUE(r.text.starts_with("status: error\n")) << r.text;
    ASSERT_TRUE(fs::equivalent(old, now)) << r.text;
    EXPECT_NE(r.text.find("; 1 path could not go"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("still there (1):\n- src/a/dev.log  it cannot be moved: "),
              std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("the two names are one file"), std::string::npos) << r.text;
    const auto held = call("rename", to_move("src/a", "lib/a", kApply));
    EXPECT_FALSE(held.text.starts_with("status: applied\n")) << held.text;
    EXPECT_TRUE(fs::equivalent(old, now));
    DWORD written = 0;
    ASSERT_TRUE(::WriteFile(process.get(), "two\n", 4, &written, nullptr));
    EXPECT_EQ(written, 4U);
    process = {};
    settle_disk();
    const auto done = move("src/a", "lib/a", kApply, 1);
    EXPECT_TRUE(done.text.starts_with("status: applied\n")) << done.text;
    EXPECT_FALSE(fs::exists(old));
    EXPECT_FALSE(there("src/a"));
    EXPECT_TRUE(fs::equivalent(now, witness));
    EXPECT_EQ(fs::hard_link_count(now), 2U);
#else
    std::ofstream process(repo() / "src/a/dev.log", std::ios::app | std::ios::binary);
    const auto r = call("rename", to_move("src/a", "lib/a", kApply));
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_FALSE(there("src/a")) << r.text;
    process << "two\n" << std::flush;
#endif
    EXPECT_EQ(slurp(repo() / "lib/a/dev.log"), "one\ntwo\n");
}

} // namespace
