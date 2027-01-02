// `rename` of a script whose imports Node reads more strictly than the resolver here does: a name
// of a package's `exports`, an ending that it asks for, a path that has to be escaped, JSON.
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using ulsp::test::MovedFiles;
using EngineMcpMoveNames = ulsp::test::MovedFilesTest;

constexpr auto kApply = R"(,"apply":true)";
constexpr auto kTill = "export const till = 1;\n";
constexpr auto kModules = "{\"type\":\"module\"}\n";

const MovedFiles kCases[] = {
    // `shop/utils/other2.ts` would be dist/utils/other2.ts.js.
    {.test = "APatternWithAnEndingForEachCondition",
     .from = "src/utils/other.ts",
     .to = "src/utils/other2.ts",
     .files = {{"package.json",
                R"({"name":"shop","exports":{"./utils/*":{"types":"./dist/utils/*.d.ts",)"
                R"("default":"./dist/utils/*.js"}}})"},
               {"src/utils/other.ts", kTill},
               {"adapters/a.ts", "import { till } from \"shop/utils/other\";\n"}},
     .after = {{"adapters/a.ts", "import { till } from \"shop/utils/other2\";\n"}}},
    // As hono has them: the types lie in a directory that no source mirrors.
    {.test = "ANameThatBecomesOneOfAPattern",
     .from = "src/helper/conninfo/index.ts",
     .to = "src/utils/moved.ts",
     .files = {{"package.json",
                R"({"name":"shop","exports":{)"
                R"("./conninfo":{"types":"./dist/types/helper/conninfo/index.d.ts",)"
                R"("import":"./dist/helper/conninfo/index.js",)"
                R"("require":"./dist/cjs/helper/conninfo/index.js"},)"
                R"("./utils/*":{"types":"./dist/types/utils/*.d.ts",)"
                R"("import":"./dist/utils/*.js","require":"./dist/cjs/utils/*.js"}}})"},
               {"src/helper/conninfo/index.ts", kTill},
               {"app/a.ts", "import { till } from 'shop/conninfo';\n"}},
     .after = {{"app/a.ts", "import { till } from 'shop/utils/moved';\n"}}},
    // Here the `*` stands for the ending too.
    {.test = "APatternWithoutAnEnding",
     .from = "src/utils/other.js",
     .to = "src/utils/other2.js",
     .files = {{"package.json", R"({"name":"shop","exports":{"./utils/*":"./src/utils/*"}})"},
               {"src/utils/other.js", kTill},
               {"app/a.js", "import { till } from 'shop/utils/other.js';\n"}},
     .after = {{"app/a.js", "import { till } from 'shop/utils/other2.js';\n"}}},
    {.test = "AnEndingInTheName",
     .from = "src/utils/other.ts",
     .to = "src/utils/other2.ts",
     .files = {{"package.json",
                R"({"name":"shop","imports":{"#utils/*.js":{"types":"./dist/utils/*.d.ts",)"
                R"("default":"./dist/utils/*.js"}}})"},
               {"src/utils/other.ts", kTill},
               {"app/a.ts", "import { till } from '#utils/other.js';\n"}},
     .after = {{"app/a.ts", "import { till } from '#utils/other2.js';\n"}}},
    {.test = "ANameThatBecomesAPathInAModuleOfNode",
     .from = "src/till.js",
     .to = "lib/till.js",
     .files = {{"package.json", R"({"type":"module","imports":{"#till":"./src/till.js"}})"},
               {"src/till.js", kTill},
               {"src/main.js", "import { till } from \"#till\";\n"},
               {"src/main.mjs", "import { till } from \"#till\";\n"}},
     .after = {{"src/main.js", "import { till } from \"../lib/till.js\";\n"},
               {"src/main.mjs", "import { till } from \"../lib/till.js\";\n"}},
     .told = {"- package.json:1  "},
     .back = false},
    {.test = "EveryFormOfARequire",
     .from = "src/till.js",
     .to = "src/desk/till.js",
     .files = {{"src/till.js", "try { require('./dep'); } catch {}\nexports.till = 1;\n"},
               {"src/dep.js", "exports.dep = 1;\n"},
               {"src/main.js", "require(\"./till\");\nif (1) require('./till');\n"
                               "const a = require(`./till`);\nmodule.require('./till');\n"
                               "import(`./till.js`);\n"}},
     .after = {{"src/desk/till.js", "try { require('../dep'); } catch {}\nexports.till = 1;\n"},
               {"src/main.js", "require(\"./desk/till\");\nif (1) require('./desk/till');\n"
                               "const a = require(`./desk/till`);\nmodule.require('./desk/till');\n"
                               "import(`./desk/till.js`);\n"}}},
    {.test = "AFragmentInADirectoryThatMoves",
     .from = "src/till",
     .to = "src/desk",
     .files = {{"src/till/open.js", kTill},
               {"src/main.js", "import { till } from \"./till/open.js#top\";\n"}},
     .after = {{"src/main.js", "import { till } from \"./desk/open.js#top\";\n"}}},
    {.test = "JsonWithoutItsEnding",
     .from = "src/cfg.json",
     .to = "src/conf/cfg.json",
     .files = {{"src/cfg.json", "{\"a\":1}"},
               {"src/main.js",
                "const c = require(\"./cfg\");\nconst d = require(\"./cfg.json\");\n"}},
     .after = {{"src/main.js",
                "const c = require(\"./conf/cfg\");\nconst d = require(\"./conf/cfg.json\");\n"}}},
};

TEST_P(EngineMcpMoveNames, EveryImportFollowsTheFile) {
    moves_there_and_back(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Cases, EngineMcpMoveNames, ::testing::ValuesIn(kCases),
                         [](const auto& c) { return c.param.test; });

class EngineMcpMoveRead : public ulsp::test::FileMoves {
protected:
    /// Nothing is written, and the answer names the import and `why`.
    void refuses(const std::map<std::string, std::string>& files, const std::string& from,
                 const std::string& to, const std::string& why) {
        write_only(files);
        start();
        const auto r = move(from, to, kApply);
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find("- src/main.js:1  import "), std::string::npos) << r.text;
        EXPECT_NE(r.text.find(why), std::string::npos) << r.text;
        expect_all(files, r.text);
    }
};

class EngineMcpMoveEscaped : public EngineMcpMoveRead,
                             public ::testing::WithParamInterface<std::string> {};

// To Node the text of an import is a URL, and to JavaScript a string.
TEST_P(EngineMcpMoveEscaped, ANewPathThatAnImportCannotSayAsItIs) {
    const auto& name = GetParam();
    const char sign = name[name.find_first_of("#%\\?")];
    refuses({{"package.json", kModules},
             {"src/till.js", kTill},
             {"src/main.js", "import { till } from \"./till.js\";\n"}},
            "src/till.js", "src/" + name + "/till.js",
            std::string("  its new path has `") + sign + "`, which an import has to escape");
}

const std::vector<std::string> kNames{
    "c#",
    "a%20b",
#if !defined(_WIN32) // where the one is a separator, and the other no letter of a name
    "de\\sk",
    "wh?t",
#endif
};

INSTANTIATE_TEST_SUITE_P(Names, EngineMcpMoveEscaped, ::testing::ValuesIn(kNames));

// What is written so already leads to the file, though no resolver here says it.
TEST_F(EngineMcpMoveRead, AnImportThatEscapesTheOldPath) {
    refuses({{"package.json", kModules},
             {"src/a b.js", kTill},
             {"src/main.js", "import { till } from \"./a%20b.js\";\n"}},
            "src/a b.js", "src/desk.js", "  it names src/a b.js by an escape or with a fragment");
}

// Node takes src/a b.js, and a bundler src/a%20b.js: whichever goes, the other one stays.
TEST_F(EngineMcpMoveRead, AnImportThatEscapesThePathBesideAFileOfThatName) {
    refuses({{"package.json", kModules},
             {"src/a b.js", kTill},
             {"src/a%20b.js", kTill},
             {"src/main.js", "import { till } from \"./a%20b.js\";\n"}},
            "src/a b.js", "src/desk.js", "  it names src/a b.js by an escape or with a fragment");
}

TEST_F(EngineMcpMoveRead, AnImportThatEscapesAPathThatStays) {
    refuses({{"package.json", kModules},
             {"src/a b.js", kTill},
             {"src/a%20b.js", kTill},
             {"src/main.js", "import { till } from \"./a%20b.js\";\n"}},
            "src/a%20b.js", "src/desk.js", "  it names src/a b.js by an escape or with a fragment");
}

TEST_F(EngineMcpMoveRead, AnImportWithAFragment) {
    refuses({{"package.json", kModules},
             {"src/till.js", kTill},
             {"src/main.js", "import { till } from \"./till.js#desk\";\n"}},
            "src/till.js", "src/desk.js", "  it names src/till.js by an escape or with a fragment");
}

// The new name begins as the old path does.
TEST_F(EngineMcpMoveRead, AnImportWithAFragmentOfAFileThatIsSetAside) {
    refuses({{"package.json", kModules},
             {"src/till.js", kTill},
             {"src/main.js", "import { till } from \"./till.js#desk\";\n"}},
            "src/till.js", "src/till.js.backup.js",
            "  it names src/till.js by an escape or with a fragment");
}

TEST_F(EngineMcpMoveRead, ImportsThatEscapeALetter) {
    const std::map<std::string, std::string> files{{"package.json", kModules},
                                                   {"src/till.js", kTill},
                                                   {"src/main.js",
                                                    "import './t\\u0069ll.js';\n"
                                                    "import './t\\x69ll.js';\n"
                                                    "import './t\\u{69}ll.js';\n"
                                                    "import '\\x2e\\u002ftill.js';\n"}};
    write_only(files);
    start();
    const auto r = move("src/till.js", "src/desk.js", kApply);
    ASSERT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    auto expected = files;
    expected.erase("src/till.js");
    expected["src/desk.js"] = kTill;
    expected["src/main.js"] = "import './desk.js';\nimport './desk.js';\n"
                              "import './desk.js';\nimport './desk.js';\n";
    expect_all(expected, r.text);
    EXPECT_FALSE(ulsp::test::fs::exists(repo() / "src/till.js"));
}

// The string would end there.
TEST_F(EngineMcpMoveRead, ANewPathWithTheQuoteOfTheImport) {
    refuses({{"src/till.js", kTill}, {"src/main.js", "import './till.js';\n"}}, "src/till.js",
            "src/it's.js", "  its new path has `'`, which an import has to escape");
}

// And here run what is in the path.
TEST_F(EngineMcpMoveRead, ANewPathWithCodeForATemplate) {
    refuses({{"src/till.js", kTill}, {"src/main.js", "import (`./till.js`);\n"}}, "src/till.js",
            "src/${x}.js", "  its new path has `$`, which an import has to escape");
}

// What is not written is told: here the first is kept, and the other can say the new path.
TEST_F(EngineMcpMoveRead, WhatIsBesideAnImportThatIsKept) {
    write_only(
        {{"src/till.js", kTill}, {"src/main.js", "import './till.js';\nimport \"./till.js\";\n"}});
    start();
    const auto r = move("src/till.js", "src/it's.js", R"(,"keep":["src/main.js:1"],"apply":true)");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    expect_all({{"src/main.js", "import './till.js';\nimport \"./it's.js\";\n"}}, r.text);
}

// 5,000 characters on one line, an icon: the index leaves such a file out, and Node does not.
TEST_F(EngineMcpMoveRead, AFileWhoseLineIsTooLongForTheIndex) {
    const std::string icon = "const icon = \"" + std::string(5000, 'M') + "\";\n";
    write_only({{"src/till.js", "import { dep } from \"./dep.js\";\n" + icon},
                {"src/dep.js", kTill},
                {"src/main.js", "import { till } from \"./till.js\";\n" + icon}});
    start();
    const auto r = move("src/till.js", "src/desk/till.js", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(r.text.find("1 file moved, 2 edits in 2 files"), std::string::npos) << r.text;
    expect_all({{"src/desk/till.js", "import { dep } from \"../dep.js\";\n" + icon},
                {"src/main.js", "import { till } from \"./desk/till.js\";\n" + icon}},
               r.text);
}

// Of the file's name there is no word in it.
TEST_F(EngineMcpMoveRead, ABundleThatImportsTheFileByAnAlias) {
    const std::string icon = "const icon = \"" + std::string(5000, 'M') + "\";\n";
    write_only(
        {{"tsconfig.json", R"({"compilerOptions":{"paths":{"@app/register":["./src/till.ts"]}}})"},
         {"src/till.ts", kTill},
         {"src/main.ts", "import { open } from '@app/register';\n" + icon}});
    start();
    const auto r = move("src/till.ts", "src/desk.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    expect_all(
        {{"src/main.ts", "import { open } from '@app/register';\n" + icon},
         {"tsconfig.json", R"({"compilerOptions":{"paths":{"@app/register":["./src/desk.ts"]}}})"}},
        r.text);
}

// What is behind such a comment is not guessed at.
TEST_F(EngineMcpMoveRead, ABundleWithALongCommentBeforeTheAlias) {
    const auto comment = "/* " + std::string(1100, 'x') + " */ ";
    const std::string icon = "const icon = \"" + std::string(5000, 'M') + "\";\n";
    write_only({{"tsconfig.json", R"({"compilerOptions":{"paths":{"@alias":["./src/till.ts"]}}})"},
                {"src/till.ts", kTill},
                {"src/main.ts", "import(" + comment + "'@alias');\n" + icon}});
    start();
    const auto r = move("src/till.ts", "src/desk.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    expect_all({{"src/main.ts", "import(" + comment + "'@alias');\n" + icon},
                {"tsconfig.json", R"({"compilerOptions":{"paths":{"@alias":["./src/desk.ts"]}}})"}},
               r.text);
}

// JavaScript takes more for a blank than a space and a line break: here a form feed, a no-break
// space and an em space.
TEST_F(EngineMcpMoveRead, ABundleWithAnotherBlankBeforeTheAlias) {
    const std::string icon = "const icon = \"" + std::string(5000, 'M') + "\";\n";
    std::map<std::string, std::string> files{
        {"tsconfig.json", R"({"compilerOptions":{"paths":{"@app/register":["./src/till.ts"]}}})"},
        {"src/till.ts", kTill}};
    auto after = files;
    after.erase("src/till.ts");
    after["tsconfig.json"] = R"({"compilerOptions":{"paths":{"@app/register":["./src/desk.ts"]}}})";
    int made = 0;
    for (const std::string blank : {"\f", "\xC2\xA0", "\xE2\x80\x83"}) {
        const auto path = "src/main" + std::to_string(++made) + ".ts";
        files[path] = "import" + blank + "'@app/register';\n" + icon;
        after[path] = files.at(path);
    }
    write_only(files);
    start();
    const auto r = move("src/till.ts", "src/desk.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    expect_all(after, r.text);
}

// Nothing in it says `src`, which an import of a module would.
TEST_F(EngineMcpMoveRead, AHeaderCalledIndexInAFileWithALongLine) {
    const std::string icon = "\nstatic const char made[] = \"" + std::string(5000, 'M') + "\";\n";
    write_only(
        {{"src/index.h", "int till(void);\n"}, {"src/icon.c", "#include \"index.h\"" + icon}});
    start();
    const auto r = move("src/index.h", "src/desk.h", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    expect_all({{"src/icon.c", "#include \"desk.h\"" + icon}}, r.text);
}

// They have nothing of the old name, and would lead to the new one.
TEST_F(EngineMcpMoveRead, BundlesWhoseImportsTheFileWouldTake) {
    const std::string icon = "\nconst char icon[] = \"" + std::string(5000, 'M') + "\";\n";
    const std::string made = "\nconst icon = \"" + std::string(5000, 'M') + "\";\n";
    write_only({{"include/desk.h", "int desk(void);\n"},
                {"src/till.h", "int till(void);\n"},
                {"src/icon.c", "#include \"desk.h\"" + icon},
                {"web/desk/index.ts", kTill},
                {"web/till.ts", kTill},
                {"web/main.ts", "import './desk';" + made}});
    start();
    const auto header = move("src/till.h", "src/desk.h", kApply);
    EXPECT_TRUE(header.text.starts_with("status: applied\n")) << header.text;
    expect_all({{"src/icon.c", "#include \"../include/desk.h\"" + icon}}, header.text);
    settle_disk();
    const auto script = move("web/till.ts", "web/desk.ts", kApply);
    EXPECT_TRUE(script.text.starts_with("status: applied\n")) << script.text;
    expect_all({{"web/main.ts", "import './desk/index';" + made}}, script.text);
}

// `./index` has no word of the directory that the file is the entry of.
TEST_F(EngineMcpMoveRead, AFileThatIsNoTextBesideTheEntryThatItImports) {
    const std::string zero = std::string(8050, '-') + std::string(1, '\0');
    write_only({{"src/shop/index.js", kTill},
                {"src/shop/blob.js", "import './index.js';\n//" + zero},
                {"src/shop/other.js", "import './none.js';\n//" + zero}});
    start();
    const auto r = move("src/shop/index.js", "src/desk/index.js", kApply);
    EXPECT_NE(r.text.find("not read, and may import it (1):\n- src/shop/blob.js  binary\n"),
              std::string::npos)
        << r.text;
}

// One that nobody reads is no file without imports: its name is there, and a person looks.
TEST_F(EngineMcpMoveRead, AFileThatIsNoText) {
    // Git takes it for text, by its first 8,000 bytes, so it is in the index; and no parser does.
    const std::string zero = std::string(8050, '-') + std::string(1, '\0');
    const auto data = "import { till } from \"./till.js\";\n//" + zero;
    write_only({{"src/till.js", kTill}, {"src/blob.js", data}, {"src/other.js", "//" + zero}});
    start();
    const auto r = move("src/till.js", "src/desk.js", R"(,"keep":["src/blob.js"],"apply":true)");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(r.text.find("not read, and may import it (1):\n- src/blob.js  binary\n"),
              std::string::npos)
        << r.text;
    expect_all({{"src/blob.js", data}, {"src/desk.js", kTill}}, r.text);
}

} // namespace
