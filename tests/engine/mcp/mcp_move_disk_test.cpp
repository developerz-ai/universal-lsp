// What `rename` of a path does to the disk where two paths are one file, where a call was stopped,
// and to what is no file of code: whatever it answers, each text is there as often as before
// (FileMoves::move counts).
#include "engine/core/hash.hpp"
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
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

// Who opens it by the link finds nothing after the move.
TEST_F(EngineMcpMoveDisk, ALinkThatLeadsToWhatMovesIsTold) {
    begin(kTill);
    fs::create_directories(repo() / "pkg");
    fs::create_symlink("../src/till.ts", repo() / "pkg/till.ts");
    fs::create_directory_symlink("src", repo() / "elsewhere"); // leads to what stays
    const auto r = move("src/till.ts", "lib/till.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(r.text.find("- pkg/till.ts  a symbolic link to ../src/till.ts\n"), std::string::npos)
        << r.text;
    EXPECT_EQ(r.text.find("- elsewhere"), std::string::npos) << r.text;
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

// Killed after the first of the old files was gone: `a` is nowhere now, and `.a` is right.
TEST_F(EngineMcpMoveDisk, ACallStoppedWhileTheOldFilesGo) {
    begin({{"app/__init__.py", ""},
           {"app/core/__init__.py", ""},
           {"app/core/b.py", "from . import a\nfrom .a import V\n"},
           {"new/__init__.py", ""},
           {"new/core/__init__.py", ""},
           {"new/core/a.py", "V = 1\n"},
           {"new/core/b.py", "from . import a\nfrom .a import V\n"},
           {"src/a/x.ts", "import { y } from './y'\nimport { o } from '../o'\n"},
           {"src/o.ts", "export const o = 1\n"},
           {"lib/b/a/x.ts", "import { y } from './y'\nimport { o } from '../../../src/o'\n"},
           {"lib/b/a/y.ts", "export const y = 1\n"}});
    const auto r = move("app/core", "new/core", kApply, 2);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_FALSE(there("app/core")) << r.text;
    settle_disk();
    const auto scripts = move("src/a", "lib/b/a", kApply, 1);
    EXPECT_TRUE(scripts.text.starts_with("status: applied\n")) << scripts.text;
    EXPECT_FALSE(there("src/a")) << scripts.text;
}

// Killed with the old file out of its place. Its directory is named by the two texts, as the writer
// names it (move_files_test.cpp has the kill itself).
TEST_F(EngineMcpMoveDisk, ACallStoppedWithAnOldFileOutOfItsPlace) {
    const std::string text = "export const a = 1\n";
    const auto tag = [](std::string_view of) {
        return std::format("{:016x}-", ulsp::core::hash64(of));
    };
    const auto aside = "src/.ulsp-tmp-" + tag(text) + tag(text) + "1/a.ts";
    begin({{"src/b.ts", "export const b = 1\n"}, {"lib/a.ts", text}, {aside, text}});
    const auto r = move("src/a.ts", "lib/a.ts", kApply, 1);
    EXPECT_TRUE(r.text.starts_with("status: applied\nsummary: src/a.ts → lib/a.ts: a call that was "
                                   "stopped had moved it"))
        << r.text;
    EXPECT_EQ(names("src"), (std::vector<std::string>{"b.ts"})) << r.text;

    // The new file is another one by now: the old one comes back, and nothing else is done.
    write_all({{"lib/a.ts", "export const a = 2\n"}, {aside, text}});
    settle_disk();
    const auto back = move("src/a.ts", "lib/a.ts", kApply);
    EXPECT_TRUE(back.text.starts_with("status: refused\n")) << back.text;
    EXPECT_NE(back.text.find("- src/a.ts\n"), std::string::npos) << back.text;
    EXPECT_EQ(slurp(repo() / "src/a.ts"), text);
}

// Both hold a `same.ts` of one text, and each has one of its own.
TEST_F(EngineMcpMoveDisk, ADirectoryOntoOneThatIsThere) {
    begin({{"src/a/x.ts", "export const x = 1\n"},
           {"src/a/same.ts", "export {}\n"},
           {"src/b/y.ts", "export const y = 1\n"},
           {"src/b/same.ts", "export {}\n"}});
    const std::string merged =
        "\nsrc/b/ was there before: what is in it stays, beside what comes\n";
    const auto preview = move("src/a", "src/b");
    EXPECT_NE(preview.text.find(merged), std::string::npos) << preview.text;
    const auto r = move("src/a", "src/b", kApply, 1);
    EXPECT_NE(r.text.find(merged), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("there before, with the text it was to have, and the old one is gone "
                          "(1):\n- src/b/same.ts\n"),
              std::string::npos)
        << r.text;
    EXPECT_EQ(names("src/b"), (std::vector<std::string>{"same.ts", "x.ts", "y.ts"})) << r.text;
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
    std::ofstream process(repo() / "src/a/dev.log", std::ios::app | std::ios::binary);
    const auto r = call("rename", to_move("src/a", "lib/a", kApply));
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
#if defined(_WIN32) // which lets nobody take a name of a file that is open so
    EXPECT_NE(r.text.find("; 1 path could not go"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("still there (1):\n- src/a/dev.log  it cannot be moved: "),
              std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("the two names are one file"), std::string::npos) << r.text;
#else
    EXPECT_FALSE(there("src/a")) << r.text;
#endif
    process << "two\n" << std::flush;
    EXPECT_EQ(slurp(repo() / "lib/a/dev.log"), "one\ntwo\n");
}

// What a call that was killed had staged is no part of the directory, and does not stay.
TEST_F(EngineMcpMoveDisk, WhatAStoppedCallHadStaged) {
    begin({{"src/a/x.ts", "import { o } from '../o'\n"},
           {"src/o.ts", "export const o = 1\n"},
           {"src/m.ts", "import './a/x'\n"}});
    const std::map<std::string, std::string> staged{
        {"lib/a/.ulsp-tmp-1/x.ts", "import { o } from '../../src/o'\n"},
        {"src/.ulsp-tmp-2/m.ts", "import '../lib/"}}; // the disk was full
    write_all(staged);
    fs::create_directories(repo() / "src/a/.ulsp-tmp-3");
    write_all({{"src/.ulsp-tmp-4/n.ts", "somebody's\n"},          // of another edit: not known here
               {"src/.ulsp-tmp-5/m.ts", files_.at("src/m.ts")}}); // perhaps the one copy of a save
    const auto r = call("rename", to_move("src/a", "lib/a", kApply));
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(names("lib/a"), (std::vector<std::string>{"x.ts"})) << r.text;
    EXPECT_FALSE(there("src/a")) << r.text;
    EXPECT_FALSE(there("src/.ulsp-tmp-2")) << r.text;
    EXPECT_EQ(slurp(repo() / "src/.ulsp-tmp-4/n.ts"), "somebody's\n");
    EXPECT_EQ(slurp(repo() / "src/.ulsp-tmp-5/m.ts"), files_.at("src/m.ts"));
    EXPECT_EQ(slurp(repo() / "src/m.ts"), "import '../lib/a/x'\n");
    for (const std::string left : {"src/.ulsp-tmp-4", "src/.ulsp-tmp-5"}) {
        EXPECT_NE(r.text.find("\n- " + left + "/\n"), std::string::npos) << left << r.text;
    }
}

// The old texts of the files that a killed process had written are beside them, in directories
// that say so. Another process may be at work in the third one.
TEST_F(EngineMcpMoveDisk, WhatAStoppedCallHadReplaced) {
    begin({{"src/a.ts", "export const a = 1\n"}, {"src/use.ts", "import '../lib/b'\n"}});
    const auto name = [](const std::string& before, const std::string& after,
                         const std::string& process) {
        return std::format("src/.ulsp-tmp-w{:016x}-{:016x}-p{}-1/use.ts",
                           ulsp::core::hash64(before), ulsp::core::hash64(after), process);
    };
    const std::string nobody = "2147483646"; // no system gives out so high a number
    const auto replaced = name("import './b'\n", "import '../lib/b'\n", nobody);
    const auto saved = name("import './c'\n", "import '../lib/b'\n", nobody);
    const auto at_work = name("import './d'\n", "import '../lib/b'\n", "1");
    write_all({{replaced, "import './b'\n"}, {saved, "a save\n"}, {at_work, "import './d'\n"}});
    const auto r = call("rename", to_move("src/a.ts", "lib/a.ts", kApply));
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_FALSE(there(replaced)) << r.text;
    EXPECT_EQ(slurp(repo() / saved), "a save\n");
    EXPECT_NE(r.text.find("left by a call that was stopped: look what is in it, then remove it "
                          "(1):\n- " +
                          saved.substr(0, saved.rfind('/') + 1) + "\n"),
              std::string::npos)
        << r.text;
#if !defined(_WIN32) // there no process has the number 1
    EXPECT_TRUE(there(at_work)) << r.text;
#endif
}

} // namespace
