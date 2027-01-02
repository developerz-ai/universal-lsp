// What `rename` does not move, and says why: what is there already, what lies outside, what its
// place says something of, and an import that no spelling keeps. Nothing is written then.
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <array>
#include <map>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace {

class EngineMcpMoveRefusals : public ulsp::test::FileMoves {
protected:
    /// Refused with `told`, whether it is asked to write or not, and every file is as it was.
    std::string refuses(const std::string& from, const std::string& to, const std::string& told) {
        std::string answer;
        for (const std::string more : {"", R"(,"apply":true)"}) {
            const auto r = move(from, to, more);
            EXPECT_FALSE(r.is_error) << r.text;
            EXPECT_FALSE(r.text.starts_with("status: applied\n")) << r.text;
            EXPECT_FALSE(r.text.starts_with("status: preview\n")) << r.text;
            EXPECT_NE(r.text.find(told), std::string::npos) << told << "\n" << r.text;
            expect_all(files_, r.text);
            answer = r.text;
        }
        return answer;
    }

    void begin(std::map<std::string, std::string> files) {
        files_ = std::move(files);
        write_all(files_);
        start();
    }

    std::map<std::string, std::string> files_;
};

TEST_F(EngineMcpMoveRefusals, NothingIsOverwritten) {
    begin({{"src/util.ts", "export const a = 1\n"}, {"src/taken.ts", "export const b = 1\n"}});
    refuses("src/util.ts", "src/taken.ts",
            "src/taken.ts is there already, and nothing is overwritten");
}

TEST_F(EngineMcpMoveRefusals, APathThatLeadsOut) {
    begin({{"src/util.ts", "export const a = 1\n"}});
    refuses("src/util.ts", "../util.ts", "\"../util.ts\" lies outside the workspace");
    refuses("src/util.ts", "/etc/util.ts", "\"/etc/util.ts\" lies outside the workspace");
    refuses("../src/util.ts", "src/b.ts", "\"../src/util.ts\" lies outside the workspace");
}

TEST_F(EngineMcpMoveRefusals, WhatIsNotThere) {
    begin({{"src/util.ts", "export const a = 1\n"}, {"src/art.bin", "x"}});
    refuses("src/utils.ts", "src/lib/utils.ts", "is no file or directory of the workspace");
    refuses("src/art.bin", "src/lib/art.bin", "is not indexed, so what imports it is not known");
}

TEST_F(EngineMcpMoveRefusals, ANameThatMayBeMeantInTwoPlaces) {
    begin({{"src/util.ts", "export const a = 1\n"}});
    const auto r = refuses("src/util.ts", "tools.ts", "may be meant beside src/util.ts");
    EXPECT_NE(r.find(R"("new_name":"src/tools.ts")"), std::string::npos) << r;
    EXPECT_NE(r.find(R"("new_name":"./tools.ts")"), std::string::npos) << r;
}

TEST_F(EngineMcpMoveRefusals, ADirectoryIsNamedWithItsSlash) {
    begin({{"src/util.ts", "export const a = 1\n"}, {"src/lib/b.ts", "import '../util'\n"}});
    const auto r = refuses("src/util.ts", "src/lib", "src/lib is a directory");
    EXPECT_NE(r.find(R"("new_name":"src/lib/")"), std::string::npos) << r;
    const auto done = move("src/util.ts", "src/lib/", R"(,"apply":true)");
    EXPECT_TRUE(done.text.starts_with("status: applied\n")) << done.text;
    expect_all({{"src/lib/util.ts", "export const a = 1\n"}, {"src/lib/b.ts", "import './util'\n"}},
               done.text);
}

TEST_F(EngineMcpMoveRefusals, ADirectoryIntoItself) {
    begin({{"src/till/a.ts", "export const a = 1\n"}});
    refuses("src/till", "src/till/old", "src/till/old is inside of what is to be moved");
}

// A preview is of what is known. A write asks the disk, and is of the text that was saved.
TEST_F(EngineMcpMoveRefusals, AFileThatChangedSinceItWasIndexed) {
    begin({{"src/util.ts", "export const a = 1\n"}, {"src/a.ts", "import './util'\n"}});
    files_["src/a.ts"] = "// saved\nimport './util'\n";
    write_all(files_); // and no watcher says so
    const auto preview = move("src/util.ts", "src/lib/util.ts");
    EXPECT_NE(preview.text.find("src/a.ts changed on disk since it was indexed"), std::string::npos)
        << preview.text;
    expect_all(files_, preview.text);
    const auto r = move("src/util.ts", "src/lib/util.ts", R"(,"apply":true)");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    expect_all({{"src/a.ts", "// saved\nimport './lib/util'\n"}}, r.text);
}

// In these languages the path is a part of what the file declares.
TEST_F(EngineMcpMoveRefusals, WhereThePlaceSaysWhatIsDeclared) {
    begin({{"src/main/java/shop/Till.java", "package shop;\npublic class Till {}\n"},
           {"shop/till.go", "package shop\n\nfunc Open() {}\n"},
           {"src/till.rs", "pub fn open() {}\n"},
           {"shop/Till.cs", "namespace Shop;\npublic class Till {}\n"},
           {"composer.json", R"({"autoload":{"psr-4":{"Shop\\":"php/"}}})"},
           {"php/Till.php", "<?php\nnamespace Shop;\nclass Till {}\n"},
           {"config/application.rb", "module Shop\n  class Application < Rails::Application\n"
                                     "  end\nend\n"},
           {"app/models/till.rb", "class Till\nend\n"}});
    const std::vector<std::pair<std::string, std::string>> kinds{
        {"src/main/java/shop/Till.java", "change its `package`"},
        {"shop/till.go", "change its `package` clause"},
        {"src/till.rs", "change the `mod` that declares it"},
        {"shop/Till.cs", "no import names a file"},
        {"php/Till.php", "`Shop\\Till` is loaded from by its name, as composer.json"},
        {"app/models/till.rb", "`Till` is loaded from by its name, as Zeitwerk does"},
    };
    for (const auto& [path, told] : kinds) {
        const auto name = path.substr(path.rfind('/') + 1);
        const auto dir = path.substr(0, path.rfind('/'));
        refuses(path, dir + "/deep/" + name, told);
    }
}

TEST_F(EngineMcpMoveRefusals, NotWhereItSaysTheSameThere) {
    begin({{"shop/till.go", "package shop\n\nfunc Open() {}\n"},
           {"config/application.rb", "module Shop\n  class Application < Rails::Application\n"
                                     "  end\nend\n"},
           {"app/models/till.rb", "class Till\nend\n"}});
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"shop/till.go", "shop/desk.go"}, {"app/models/till.rb", "app/services/till.rb"}}) {
        const auto r = move(from, to, R"(,"apply":true)");
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
        EXPECT_EQ(ulsp::test::slurp(repo() / to), files_.at(from)) << r.text;
    }
}

// go/build reads the end of the name, `_test` left out, and nothing before the first `_`
// (goodOSArchFile); one that begins with `_` it leaves out.
TEST_F(EngineMcpMoveRefusals, AGoFileThatWouldBeInOtherBuilds) {
    const std::vector<std::pair<std::string, std::string>> others{
        {"till.go", "till_test.go"},
        {"till_linux_helper.go", "till_helper_linux.go"},
        {"store_linux_impl.go", "store_linux.go"},
        {"linux.go", "a_linux.go"},
        {"a_linux.go", "a_linux_amd64.go"},
        {"a_arm64_linux.go", "a_linux_arm64.go"},
        {"b_windows_test.go", "b_test.go"},
        {"b.go", "_b.go"}};
    const std::vector<std::pair<std::string, std::string>> same{
        {"c_linux_a.go", "c_linux_b.go"},
        {"d_arm64_linux.go", "d_linux.go"},
        {"e_linux_arm64_test.go", "f_linux_arm64_test.go"},
        {"windows.go", "darwin.go"}};
    std::map<std::string, std::string> files;
    for (const auto* list : {&others, &same}) {
        for (const auto& [from, to] : *list) {
            files["shop/" + from] = "package shop\n";
        }
    }
    begin(files);
    for (const auto& [from, to] : others) {
        refuses("shop/" + from, "shop/" + to, "change its `package` clause");
    }
    for (const auto& [from, to] : same) {
        const auto r = move("shop/" + from, "shop/" + to);
        EXPECT_TRUE(r.text.starts_with("status: preview\n")) << r.text;
    }
}

// The go command gives the compiler the files of a package in the order of their names, and in that
// order it runs what they initialize.
TEST_F(EngineMcpMoveRefusals, AGoFileWhoseInitChangesPlacesIsTold) {
    const std::string init = "package shop\n\nfunc init() { Open() }\n";
    begin({{"shop/m.go", init},
           {"shop/z.go", init},
           {"shop/b.go", "package shop\n\nfunc Open() {}\n\ntype T int\n\nfunc (T) init() {}\n"},
           {"shop/k_test.go", init}});
    for (const auto& [to, told] : std::vector<std::pair<std::string, std::string>>{
             {"shop/a.go",
              "what changes with the new name, whatever imports it (1):\n- the `init` of "
              "shop/a.go will run before that of shop/m.go, and runs after it now"},
             {"shop/n.go", ""}}) {
        const auto r = move("shop/z.go", to);
        EXPECT_TRUE(r.text.starts_with("status: preview\n")) << r.text;
        EXPECT_EQ(r.text.find("what changes with the new name") == std::string::npos, told.empty())
            << r.text;
        EXPECT_NE(r.text.find(told), std::string::npos) << r.text;
    }
    const auto without = move("shop/b.go", "shop/x.go");
    EXPECT_EQ(without.text.find("what changes"), std::string::npos) << without.text;
}

// A build for Android takes the files of Linux too, one for illumos those of Solaris, and one for
// iOS those of macOS.
TEST_F(EngineMcpMoveRefusals, AGoFileOfASystemThatIsBuiltWithAnother) {
    const std::string init = "package shop\n\nfunc init() {}\n";
    const std::vector<std::pair<std::string, std::string>> systems{
        {"linux", "android"}, {"solaris", "illumos"}, {"darwin", "ios"}};
    std::map<std::string, std::string> files{{"shop/c_windows.go", init}};
    for (const auto& [wide, narrow] : systems) {
        files.emplace("shop/a_" + wide + ".go", init);
        files.emplace("shop/b_" + narrow + ".go", init);
    }
    begin(files);
    for (const auto& [wide, narrow] : systems) {
        const auto r = move("shop/a_" + wide + ".go", "shop/z_" + wide + ".go");
        EXPECT_NE(r.text.find("the `init` of shop/z_" + wide +
                              ".go will run after that of shop/b_" + narrow + ".go"),
                  std::string::npos)
            << r.text;
    }
    const auto alone = move("shop/c_windows.go", "shop/a_windows.go");
    EXPECT_TRUE(alone.text.starts_with("status: preview\n")) << alone.text;
    EXPECT_EQ(alone.text.find("what changes"), std::string::npos) << alone.text;
}

// The one import is listed, and `keep` says that it is edited in the same change.
TEST_F(EngineMcpMoveRefusals, AnImportThatNoSpellingKeeps) {
    begin({{"packages/ui/package.json",
            R"({"name":"@acme/ui","exports":{"./button":"./src/button.ts"}})"},
           {"packages/ui/src/button.ts", "export const a = 1\n"},
           {"packages/ui/src/b.ts", "import { a } from './button'\n"},
           {"packages/web/package.json", R"({"name":"@acme/web"})"},
           {"packages/web/a.ts", "import { a } from '@acme/ui/button'\n"}});
    const std::string to = "packages/ui/lib/press.ts";
    const auto preview = move("packages/ui/src/button.ts", to);
    EXPECT_NE(preview.text.find("; 1 import cannot be followed, so apply is refused"),
              std::string::npos)
        << preview.text;
    const auto r = move("packages/ui/src/button.ts", to, R"(,"apply":true)");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("- packages/web/a.ts:1  import { a } from '@acme/ui/button'\n"),
              std::string::npos)
        << r.text;
    expect_all(files_, r.text);
    const auto keep = std::string(R"(,"keep":["packages/web/a.ts:1"])");
    EXPECT_NE(r.text.find(keep.substr(1)), std::string::npos) << r.text;
    const auto kept = move("packages/ui/src/button.ts", to, keep + R"(,"apply":true)");
    EXPECT_TRUE(kept.text.starts_with("status: applied\n")) << kept.text;
    EXPECT_NE(kept.text.find("kept as they are: 1\n"), std::string::npos) << kept.text;
    expect_all({{"packages/ui/src/b.ts", "import { a } from '../lib/press'\n"},
                {"packages/web/a.ts", files_.at("packages/web/a.ts")}},
               kept.text);
}

// Whoever edits the imports first and then moves the file has said where it goes.
TEST_F(EngineMcpMoveRefusals, AnImportThatIsWrittenAlreadyIsNoReason) {
    begin({{"app/__init__.py", ""},
           {"app/core/__init__.py", ""},
           {"app/till.py", "def open():\n    return 1\n"},
           {"main.py", "from app.core.till import open\n"},
           {"src/util.ts", "export const a = 1\n"},
           {"src/b.ts", "import { a } from './lib/util'\n"}});
    const std::vector<std::array<std::string, 3>> moves{
        {"app/till.py", "app/core/till.py", "- main.py:1  from app.core.till import open\n"},
        {"src/util.ts", "src/lib/util.ts", "- src/b.ts:1  import { a } from './lib/util'\n"}};
    for (const auto& [from, to, told] : moves) {
        const auto r = move(from, to, R"(,"apply":true)");
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
        EXPECT_NE(r.text.find("1 file moved, 0 edits in 0 files"), std::string::npos) << r.text;
        EXPECT_NE(r.text.find("imports that led nowhere, and will lead to it (1):\n" + told),
                  std::string::npos)
            << r.text;
    }
}

// An answer is cut at its cap, and what is to be decided comes last in it.
TEST_F(EngineMcpMoveRefusals, ADirectoryThatManyImportIsToldInOneAnswer) {
    constexpr std::size_t importers = 300;
    std::map<std::string, std::string> files{{"src/late.ts", "import { a } from './desk/part0'\n"},
                                             {"src/a.test.ts", "jest.mock('./till/part0')\n"}};
    for (int i = 0; i < 40; ++i) {
        files["src/till/part" + std::to_string(i) + ".ts"] = "export const a = 1\n";
    }
    for (std::size_t i = 0; i < importers; ++i) {
        files["src/use/user" + std::to_string(i) + ".ts"] = "import { a } from '../till/part1'\n";
    }
    begin(files);
    for (const std::string apply : {"", R"(,"apply":true)"}) {
        const auto r = move("src/till", "src/desk", apply);
        SCOPED_TRACE(r.text);
        EXPECT_LE(r.text.size(), ulsp::render::max_budget_chars);
        EXPECT_NE(r.text.find("rename from src/till/\nrename to src/desk/\n40 files in it\n"),
                  std::string::npos);
        std::size_t shown = 0;
        for (auto at = r.text.find("\n--- a/"); at != std::string::npos;
             at = r.text.find("\n--- a/", at + 1)) {
            ++shown;
        }
        EXPECT_GT(shown, 30U);
        const auto rest = std::to_string(importers - shown);
        EXPECT_NE(r.text.find("not shown, for want of room: " + rest + " edits in " + rest +
                              " files\n- src/use/user"),
                  std::string::npos);
        EXPECT_NE(r.text.find("- +" + std::to_string(importers - shown - 30) + " more\n"),
                  std::string::npos);
        EXPECT_NE(r.text.find("- src/late.ts:1  import { a } from './desk/part0'\n"),
                  std::string::npos);
        EXPECT_NE(r.text.find("- src/a.test.ts:1  jest.mock('./till/part0')\n"), std::string::npos);
    }
    EXPECT_EQ(ulsp::test::slurp(repo() / "src/use/user299.ts"),
              "import { a } from '../desk/part1'\n");
}

TEST_F(EngineMcpMoveRefusals, AFileThatWouldHideALibrary) {
    begin({{"app/till.py", "def open():\n    return 1\n"}, {"main.py", "import requests\n"}});
    const auto r = move("app/till.py", "./requests.py", R"(,"apply":true)");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("- main.py:1  import requests\n  it names no file of the workspace, and "
                          "would name requests.py\n"),
              std::string::npos)
        << r.text;
    expect_all(files_, r.text);
}

TEST_F(EngineMcpMoveRefusals, AHeaderThatWouldHideTheSystems) {
    begin({{"src/types.h", "#pragma once\nint own();\n"},
           {"src/main.c", "#include <sys/types.h>\nint main() { return 0; }\n"}});
    const auto r = move("src/types.h", "include/sys/types.h", R"(,"apply":true)");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("- src/main.c:1  "), std::string::npos) << r.text;
    expect_all(files_, r.text);
}

// One word is a path as well as a name, and what is there says which. Where both are, it is asked:
// the one that is not meant is written all over the project.
TEST_F(EngineMcpMoveRefusals, ASymbolCalledWhatADirectoryIs) {
    begin({{"store/a.py", "def store():\n    return 1\n"}, {"main.py", "import store.a\n"}});
    const auto r = refuses("store", "shop", "\"store\" is a directory and the name of 1 symbol");
    EXPECT_NE(r.find("- directory ./store\n- function store (store/a.py:1) #"), std::string::npos)
        << r;
    EXPECT_NE(r.find(R"("handle":"./store")"), std::string::npos) << r;
    std::smatch handle;
    ASSERT_TRUE(std::regex_search(r, handle, std::regex("\"handle\":\"(#[^\"]+)\""))) << r;
    const auto symbol = move(handle[1], "shop");
    EXPECT_NE(symbol.text.find("store → shop #"), std::string::npos) << symbol.text;

    const auto path = move("./store", "shop", R"(,"apply":true)");
    EXPECT_TRUE(path.text.starts_with("status: applied\n")) << path.text;
    expect_all({{"shop/a.py", files_.at("store/a.py")}, {"main.py", "import shop.a\n"}}, path.text);
}

// It took the symbol without a word, for the index has no such file. No call moves that one, so
// none is offered.
TEST_F(EngineMcpMoveRefusals, ASymbolCalledWhatAFileIsThatIsNotIndexed) {
    begin({{"src/a.ts", "export class Till {}\n"},
           {"Till", "no language's\n"},
           {"src/b.ts", "export class Desk {}\n"},
           {"desk", "no language's\n"}});
    const auto r = refuses("Till", "Chest", "\"Till\" is a file and the name of 1 symbol");
    EXPECT_NE(r.find("- file ./Till, which is not indexed: `git mv` moves it\n"
                     "- class Till (src/a.ts:1) #"),
              std::string::npos)
        << r;
    EXPECT_EQ(r.find(R"("handle":"./Till")"), std::string::npos) << r;
    std::smatch handle;
    ASSERT_TRUE(std::regex_search(r, handle, std::regex("\"handle\":\"(#[^\"]+)\""))) << r;
    const auto symbol = move(handle[1], "Chest", R"(,"apply":true)");
    EXPECT_TRUE(symbol.text.starts_with("status: applied\n")) << symbol.text;
    expect_all({{"src/a.ts", "export class Chest {}\n"}, {"Till", files_.at("Till")}}, symbol.text);
    // A disk that takes one spelling for another has no file of the name for that.
    const auto other = move("Desk", "Table");
    EXPECT_TRUE(other.text.starts_with("status: preview\n")) << other.text;
}

TEST_F(EngineMcpMoveRefusals, AWordThatOnlyAPathIs) {
    begin({{"inc/a.ts", "export const a = 1\n"},
           {"main.ts", "import { a } from './inc/a'\n"},
           {"note", "no language's\n"}});
    const auto r = move("inc", "lib", R"(,"apply":true)");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    expect_all({{"lib/a.ts", files_.at("inc/a.ts")}, {"main.ts", "import { a } from './lib/a'\n"}},
               r.text);
    const auto loose = move("note", "notes", R"(,"apply":true)");
    EXPECT_NE(loose.text.find("\"note\" is not indexed"), std::string::npos) << loose.text;
    const auto none = move("inch", "lib");
    EXPECT_TRUE(none.text.starts_with("status: not_found\n")) << none.text;
}

#if !defined(_WIN32)
TEST_F(EngineMcpMoveRefusals, ALinkOnTheWayLeadsElsewhere) {
    const ulsp::test::fs::path outside = repo().parent_path() / "outside";
    ulsp::test::fs::create_directories(outside);
    ulsp::test::spit(repo() / "src/util.ts", "export const a = 1\n");
    ulsp::test::fs::create_directory_symlink(outside, repo() / "src/out");
    begin({{"src/util.ts", "export const a = 1\n"}});
    const auto r = move("src/util.ts", "src/out/util.ts", R"(,"apply":true)");
    EXPECT_NE(r.text.find("is a symbolic link, which leads elsewhere"), std::string::npos)
        << r.text;
    EXPECT_TRUE(ulsp::test::fs::is_empty(outside)) << r.text;
    expect_all(files_, r.text);
}

TEST_F(EngineMcpMoveRefusals, ADirectoryWithALinkInIt) {
    ulsp::test::spit(repo() / "src/till/a.ts", "export const a = 1\n");
    ulsp::test::fs::create_symlink("a.ts", repo() / "src/till/b.ts");
    begin({{"src/till/a.ts", "export const a = 1\n"}});
    refuses("src/till", "src/shop", "src/till/b.ts is a symbolic link");
}
#endif

} // namespace
