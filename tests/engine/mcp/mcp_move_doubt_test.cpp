// What `rename` of a path cannot prove is named: an import that nothing here can place and that
// spells the file, a path in the moved file that means another one from there, a spelling that a
// package or a runtime does not take.
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using ulsp::test::MovedFiles;

constexpr auto kApply = R"(,"apply":true)";
constexpr auto kTill = "export const till = 1;\n";
constexpr auto kUse = "import { till } from \"@/till\";\n";

struct Doubt {
    std::string test;
    std::string from;
    std::string to;
    std::map<std::string, std::string> files;
    std::vector<std::string> told; // lines of the answer
};

std::ostream& operator<<(std::ostream& out, const Doubt& c) {
    return out << c.test;
}

class EngineMcpMoveDoubt : public ulsp::test::FileMoves,
                           public ::testing::WithParamInterface<Doubt> {};

// Each of them would no longer find it: nothing is written before somebody has looked.
const Doubt kStops[] = {
    {.test = "AnAliasOfABundler",
     .from = "src/till.js",
     .to = "src/lib/desk.js",
     .files = {{"package.json", R"({"name":"x","type":"module"})"},
               {"vite.config.js", "export default { resolve: { alias: { '@': '/src' } } };\n"},
               {"src/till.js", kTill},
               {"src/main.js", kUse},
               {"src/App.vue", "<script setup>\nimport { till } from \"@/till.js\";\n</script>\n"}},
     .told = {"- src/main.js:1  import { till } from \"@/till\";\n  nothing that is read here says "
              "where `@/till` leads, and src/till.js fits\n",
              "- src/App.vue:2  import { till } from \"@/till.js\";\n"}},
    // `ui` is a script there, and no package that anybody asks for.
    {.test = "AnAliasCalledLikeAnotherFieldOfAPackageJson",
     .from = "src/till.js",
     .to = "src/lib/till.js",
     .files = {{"package.json", R"({"name":"x","scripts":{"ui":"vite"}})"},
               {"src/till.js", kTill},
               {"src/main.js", "import { till } from \"ui/till\";\n"}},
     .told = {"- src/main.js:1  import { till } from \"ui/till\";\n"}},
    // `ui` is a package to the files of other/ alone.
    {.test = "AnAliasCalledLikeAPackageOfAnotherPackage",
     .from = "src/till.js",
     .to = "src/lib/till.js",
     .files = {{"package.json", R"({"name":"x"})"},
               {"other/package.json", R"({"name":"o","dependencies":{"ui":"1"}})"},
               {"src/till.js", kTill},
               {"src/main.js", "import { till } from \"ui/till\";\n"}},
     .told = {"- src/main.js:1  import { till } from \"ui/till\";\n"}},
    {.test = "PathsOfATsconfigThatIsExtended",
     .from = "src/till.ts",
     .to = "src/lib/till.ts",
     .files = {{"tsconfig.base.json", R"({"compilerOptions":{"paths":{"@/*":["./src/*"]}}})"},
               {"tsconfig.json", R"({"extends":"./tsconfig.base.json"})"},
               {"src/till.ts", kTill},
               {"src/main.ts", kUse}},
     .told = {"- src/main.ts:1  import { till } from \"@/till\";\n"}},
    {.test = "PathsOfATsconfigThatIsReferenced",
     .from = "src/till.ts",
     .to = "src/lib/till.ts",
     .files = {{"tsconfig.app.json", R"({"compilerOptions":{"paths":{"@/*":["./src/*"]}}})"},
               {"tsconfig.json", R"({"files":[],"references":[{"path":"./tsconfig.app.json"}]})"},
               {"src/till.ts", kTill},
               {"src/main.ts", kUse}},
     .told = {"- src/main.ts:1  import { till } from \"@/till\";\n"}},
    {.test = "ADirectoryBehindAnAlias",
     .from = "src/shop",
     .to = "src/desk",
     .files = {{"package.json", R"({"name":"x"})"},
               {"src/shop/index.js", kTill},
               {"src/shop/open.js", kTill},
               {"src/main.js",
                "import { till } from \"~/shop\";\nexport * from \"~/shop/open\";\n"}},
     .told = {"- src/main.js:1  import { till } from \"~/shop\";\n",
              "- src/main.js:2  export * from \"~/shop/open\";\n"}},
    {.test = "PythonBelowASourceRoot",
     .from = "src/deep/pkg/till.py",
     .to = "src/deep/pkg/desk.py",
     .files = {{"src/deep/pkg/__init__.py", ""},
               {"src/deep/pkg/till.py", "x = 1\n"},
               {"main.py", "from pkg.till import x\nfrom pkg import till\nimport pkg.till\n"}},
     .told = {"- main.py:1  from pkg.till import x\n", "- main.py:2  from pkg import till\n",
              "- main.py:3  import pkg.till\n"}},
    {.test = "ANamespacePackage",
     .from = "app/core",
     .to = "app/engine",
     .files = {{"app/core/till.py", "VAL = 1\n"},
               {"main.py",
                "import app.core.till\nfrom app.core import till\nfrom app import core\n"}},
     .told = {"- main.py:3  from app import core\n"}},
    {.test = "AnIncludeThatTwoHeadersFit",
     .from = "src/core/till.h",
     .to = "src/core/desk.h",
     .files = {{"src/core/till.h", "int till_open(void);\n"},
               {"src/other/till.h", "int other_open(void);\n"},
               {"app/main.c", "#include \"till.h\"\nint main(void) { return 0; }\n"}},
     .told = {"- app/main.c:1  #include \"till.h\"\n"}},
    // The include is right again once the build says the new directory.
    {.test = "AnIncludeDirectoryThatMovesItself",
     .from = "inc",
     .to = "include",
     .files = {{"compile_commands.json",
                R"([{"file":"app/main.c","command":"cc -Iinc -c app/main.c"}])"},
               {"inc/till.h", "int till_open(void);\n"},
               {"app/main.c", "#include \"till.h\"\nint main(void) { return 0; }\n"}},
     .told = {"- app/main.c:1  #include \"till.h\"\n  it is found in the include directory inc, "
              "which moves"}},
    {.test = "AnIncludeDirectoryThatMovesWithTheOneItIsIn",
     .from = "src",
     .to = "lib",
     .files = {{"compile_commands.json",
                R"([{"file":"app/main.c","command":"cc -Isrc/inc -c app/main.c"}])"},
               {"src/inc/till.h", "int till_open(void);\n"},
               {"app/main.c", "#include <till.h>\nint main(void) { return 0; }\n"}},
     .told = {"- app/main.c:1  #include <till.h>\n  it is found in the include directory src/inc, "
              "which moves"}},
    // No index has read it, and nothing in it says `hdr`.
    {.test = "AnIncludeInAFileWithALongLine",
     .from = "hdr",
     .to = "headers",
     .files = {{"compile_commands.json",
                R"([{"file":"app/icon.c","command":"cc -Ihdr -c app/icon.c"}])"},
               {"hdr/till.h", "int till_open(void);\n"},
               {"app/icon.c", "#include \"till.h\"\nstatic const char made[] = \"" +
                                  std::string(5000, 'M') + "\";\n"}},
     .told = {"- app/icon.c:1  #include \"till.h\"\n  it is found in the include directory hdr, "
              "which moves"}},
    // An include has no name for a directory.
    {.test = "AnIncludeOfAnIndexInAFileWithALongLine",
     .from = "hdr",
     .to = "headers",
     .files = {{"compile_commands.json",
                R"([{"file":"app/icon.c","command":"cc -Ihdr -c app/icon.c"}])"},
               {"hdr/index.h", "int till_open(void);\n"},
               {"app/icon.c", "#include \"index.h\"\nstatic const char made[] = \"" +
                                  std::string(5000, 'M') + "\";\n"}},
     .told = {"- app/icon.c:1  #include \"index.h\"\n  it is found in the include directory hdr, "
              "which moves"}},
    // Sass takes neither while both are there.
    {.test = "ASassModuleAndAPartialOfItsName",
     .from = "colors.scss",
     .to = "paint.scss",
     .files = {{"colors.scss", "$red: red;\n"},
               {"_colors.scss", "$red: blue;\n"},
               {"main.scss", "@use \"colors\";\na { color: colors.$red; }\n"}},
     .told = {"- main.scss:1  @use \"colors\";\n  it may be of _colors.scss or of colors.scss, and "
              "nothing says which\n"}},
};

TEST_P(EngineMcpMoveDoubt, StopsTheMoveAndIsNamed) {
    const auto& c = GetParam();
    write_only(c.files);
    start();
    const auto preview = move(c.from, c.to);
    EXPECT_NE(preview.text.find("so apply is refused"), std::string::npos) << preview.text;
    const auto r = move(c.from, c.to, kApply);
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    for (const auto& told : c.told) {
        EXPECT_NE(r.text.find(told), std::string::npos) << told << "\n" << r.text;
    }
    expect_all(c.files, r.text);
}

INSTANTIATE_TEST_SUITE_P(Cases, EngineMcpMoveDoubt, ::testing::ValuesIn(kStops),
                         [](const auto& c) { return c.param.test; });

class EngineMcpMoveTold : public ulsp::test::FileMoves {
protected:
    /// Moves it, and the answer has `told` and none of `untold`.
    std::string moves(const std::map<std::string, std::string>& files, const std::string& from,
                      const std::string& to, const std::vector<std::string>& told,
                      const std::vector<std::string>& untold = {}) {
        write_only(files);
        start();
        const auto r = move(from, to, kApply);
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
        for (const auto& each : told) {
            EXPECT_NE(r.text.find(each), std::string::npos) << each << "\n" << r.text;
        }
        for (const auto& each : untold) {
            EXPECT_EQ(r.text.find(each), std::string::npos) << each << "\n" << r.text;
        }
        return r.text;
    }
};

// A package is called like a file of nearly every project: that alone stops no move.
TEST_F(EngineMcpMoveTold, APackageOfTheNameIsNoReason) {
    moves({{"package.json", R"({"name":"x","dependencies":{"@angular/core":"1","debug":"4"}})"},
           {"src/core.ts", kTill},
           {"src/main.ts", "import { Component } from '@angular/core';\n"
                           "import till from 'debug';\nimport { join } from 'node:core';\n"}},
          "src/core.ts", "src/lib/core.ts", {"1 file moved, 0 edits in 0 files"},
          {"- src/main.ts"});
}

TEST_F(EngineMcpMoveTold, AWordThatMayBeOfItIsNamed) {
    moves({{"requests.py", "x = 1\n"},
           {"tool/debug.js", kTill},
           {"tool/main.js", "import debug from 'debug';\n"}},
          "tool/debug.js", "tool/lib/debug.js",
          {"imports that nothing here can place, and that may be of it (1):\n"
           "- tool/main.js:1  import debug from 'debug';\n"});
}

// The first of two importers has a package of the name, and the other has none.
TEST_F(EngineMcpMoveTold, APackageThatOneOfTwoFilesHas) {
    moves({{".gitignore", "node_modules/\n"},
           {"a/node_modules/till/index.js", "module.exports = 1;\n"},
           {"a/main.js", "import 'till';\n"},
           {"b/main.js", "import 'till';\n"},
           {"src/till.js", kTill}},
          "src/till.js", "src/desk.js",
          {"imports that nothing here can place, and that may be of it (1):\n"
           "- b/main.js:1  import 'till';\n"},
          {"- a/main.js"});
}

// `rootDirs` lays two directories over another, and is not read here.
TEST_F(EngineMcpMoveTold, APathThatLeadsNowhereAndHasTheName) {
    moves({{"tsconfig.json", R"({"compilerOptions":{"rootDirs":["src","made"]}})"},
           {"made/a/till.ts", kTill},
           {"src/a/main.ts", "import { till } from \"./till\";\nimport \"./lamp\";\n"}},
          "made/a/till.ts", "made/a/desk.ts",
          {"imports that nothing here can place, and that may be of it (1):\n"
           "- src/a/main.ts:1  import { till } from \"./till\";\n"});
}

// A directory is what `./till` means where something in it is a module, indexed or not.
TEST_F(EngineMcpMoveTold, ADirectoryOfTheNameThatIsNoModule) {
    moves({{"made/a/till.ts", kTill},
           {"src/a/main.ts", "import { till } from \"./till\";\n"},
           {"src/a/till/note.txt", "n\n"}},
          "made/a/till.ts", "made/a/desk.ts",
          {"- src/a/main.ts:1  import { till } from \"./till\";\n"});
}

TEST_F(EngineMcpMoveTold, NotADirectoryOfTheNameWithAModuleThatIsIgnored) {
    moves({{".gitignore", "src/a/till/\n"},
           {"made/a/till.ts", kTill},
           {"src/a/main.ts", "import { till } from \"./till\";\n"},
           {"src/a/till/index.mjs", kTill}},
          "made/a/till.ts", "made/a/desk.ts", {"1 file moved"}, {"- src/a/main.ts:1"});
}

TEST_F(EngineMcpMoveTold, WhatTheMovedFileNamesByItsPlace) {
    moves({{"src/dep.ts", "export const dep = 1;\n"},
           {"src/near.test.ts", kTill},
           {"src/till.test.ts",
            "import { dep } from \"./dep\";\nvi.mock(\"./dep\");\n"
            "jest.mock('./dep', () => ({}));\nconst a = lazy(`./dep`);\n"
            "const c = require.resolve(\"./dep\");\nconst d = new URL(\"./dep.ts\", x);\n"
            "const e = \"./nowhere\";\nconst f = 'dep';\n"}},
          "src/till.test.ts", "tests/unit/till.test.ts",
          {"paths in what moves that lead elsewhere from the new place (5):\n"
           "- src/till.test.ts:2  vi.mock(\"./dep\");\n",
           "- src/till.test.ts:3  jest.mock('./dep', () => ({}));\n",
           "- src/till.test.ts:4  const a = lazy(`./dep`);\n",
           "- src/till.test.ts:5  const c = require.resolve(\"./dep\");\n",
           "- src/till.test.ts:6  const d = new URL(\"./dep.ts\", x);\n"},
          {"- src/till.test.ts:7", "- src/till.test.ts:8"});
}

TEST_F(EngineMcpMoveTold, WhatTheMovedFileNamesWithABlankInIt) {
    moves({{"src/my data.txt", "D"},
           {"src/till.js", "const a = new URL(\"./my data.txt\", import.meta.url);\n"
                           "const b = \"./no data.txt\";\n"
                           "const c = new URL('./my data.txt#top', import.meta.url);\n"}},
          "src/till.js", "src/desk/till.js",
          {"- src/till.js:1  const a", "- src/till.js:3  const c"}, {"- src/till.js:2"});
}

TEST_F(EngineMcpMoveTold, WhatAMovedPageNamesByItsPlace) {
    moves({{"a/q.html", "<p>q</p>\n"},
           {"a/i.png", "png"},
           {"s.css", "a{}\n"},
           {"a/p.html", "<img src=\"i.png\">\n<a href=\"q.html#top\">q</a>\n"
                        "<a href=\"https://q.html/q.html\">q</a>\n<a href=\"none.html\">n</a>\n"}},
          "a/p.html", "b/c/p.html",
          {"- a/p.html:1  <img src=\"i.png\">\n", "- a/p.html:2  <a href=\"q.html#top\">q</a>\n"},
          {"- a/p.html:3", "- a/p.html:4"});
}

// A path with a slash before it, behind the directory of the file, is of that directory.
TEST_F(EngineMcpMoveTold, BehindItsDirectoryInAScript) {
    moves({{"src/data.txt", "D"},
           {"top.txt", "T"},
           {"src/till.js", "const a = read(__dirname + \"/data.txt\");\n"
                           "const b = read(`${__dirname}/data.txt`);\n"
                           "const c = read(path.dirname(__dirname) + '/top.txt');\n"
                           "const d = read(import.meta.dirname + '/data.txt');\n"
                           "const e = read(root + \"/data.txt\");\n"
                           "const f = read(__dirname + '/none.txt');\n"}},
          "src/till.js", "src/desk/till.js",
          {"paths in what moves that lead elsewhere from the new place (4):\n"
           "- src/till.js:1  const a",
           "- src/till.js:2  const b", "- src/till.js:3  const c", "- src/till.js:4  const d"});
}

TEST_F(EngineMcpMoveTold, BehindItsDirectoryInPhp) {
    moves({{"src/data.txt", "D"},
           {"conf/app.php", "<?php return ['a' => 1];\n"},
           {"src/till.php", "<?php\n$a = file_get_contents(__DIR__ . \"/data.txt\");\n"
                            "$b = require dirname(__DIR__) . '/conf/app.php';\n"
                            "$c = require dirname(__DIR__, 2) . '/conf/app.php';\n"
                            "$d = read(dirname(__FILE__) . '/data.txt');\n"}},
          "src/till.php", "src/desk/till.php",
          {"from the new place (3):\n- src/till.php:2  $a", "- src/till.php:3  $b",
           "- src/till.php:5  $d"});
}

// One level is what it goes up without a number too.
TEST_F(EngineMcpMoveTold, BehindADirectoryThatIsCountedInPhp) {
    std::map<std::string, std::string> files{
        {"src/data.txt", "D"},
        {"src/app/main.php", "<?php\n$a = fopen(dirname(__DIR__, 1) . '/data.txt', 'r');\n"
                             "$b = fopen(dirname(__DIR__, 12) . '/data.txt', 'r');\n"}};
    moves(files, "src/app/main.php", "lib/app/main.php",
          {"from the new place (1):\n- src/app/main.php:2  $a"});
}

TEST_F(EngineMcpMoveTold, BehindItsDirectoryInPython) {
    moves({{"app/data.txt", "D"},
           {"top.txt", "T"},
           {"app/till.py",
            "import os\nA = open(os.path.dirname(__file__) + \"/data.txt\")\n"
            "B = os.path.dirname(os.path.dirname(os.path.abspath(__file__))) + '/top.txt'\n"}},
          "app/till.py", "app/desk/till.py",
          {"from the new place (2):\n- app/till.py:2  A", "- app/till.py:3  B"});
}

TEST_F(EngineMcpMoveTold, BehindItsDirectoryInRuby) {
    moves({{"lib/data.txt", "D"},
           {"lib/till.rb", "a = File.read(\"#{__dir__}/data.txt\")\n"
                           "b = File.read(File.dirname(__FILE__) + '/data.txt')\n"}},
          "lib/till.rb", "lib/desk/till.rb",
          {"from the new place (2):\n- lib/till.rb:1  a", "- lib/till.rb:2  b"});
}

// One file of those that a name made at run time may mean.
TEST_F(EngineMcpMoveTold, APathThatIsMadeWhenItRuns) {
    moves({{"src/locales/en.js", kTill},
           {"src/locales/de.js", kTill},
           {"src/main.js", "const a = (l) => import(`./locales/${l}.js`);\n"
                           "const b = (l) => import(`./locales/${l}.json`);\n"
                           "const c = (l) => import(`./other/${l}.js`);\n"}},
          "src/locales/en.js", "src/locales/english.js",
          {"- src/main.js:1  const a = (l) => import(`./locales/${l}.js`);\n"},
          {"- src/main.js:2", "- src/main.js:3"});
}

TEST_F(EngineMcpMoveTold, APartialThatSassIsToldToLoad) {
    moves({{"css/s/_till.scss", "$a: 1;\n"},
           {"css/main.scss", "@use \"sass:meta\";\n@include meta.load-css(\"s/till\");\n"}},
          "css/s/_till.scss", "css/s/_desk.scss",
          {"- css/main.scss:2  @include meta.load-css(\"s/till\");\n"});
}

// A list of the places that nobody looked at would be longer than the answer.
TEST_F(EngineMcpMoveTold, WhereNobodySearched) {
    const std::string line =
        "not searched for it: ignored files, binary ones (UTF-16 is to git), files over 4 MiB, "
        "and kinds that ulsp does not read (.txt, .ini, justfile)\n";
    const auto text = moves({{"src/till.ts", kTill}, {"justfile", "run:\n  node src/till.ts\n"}},
                            "src/till.ts", "src/desk.ts", {line});
    EXPECT_EQ(text.find(line), text.rfind(line)) << text;
}

// What goes along is still beside it.
TEST_F(EngineMcpMoveTold, NotWhatMovesWithIt) {
    moves({{"src/a/dep.ts", kTill}, {"src/a/till.test.ts", "vi.mock(\"./dep\");\n"}}, "src/a",
          "src/b", {"2 files moved"}, {"paths in what moves"});
}

TEST_F(EngineMcpMoveTold, ARelativeModuleInAString) {
    moves({{"app/__init__.py", ""},
           {"app/till.py", "VAL = 1\n"},
           {"app/m.py", "import importlib\nt = importlib.import_module(\".till\", __package__)\n"}},
          "app/till.py", "app/desk.py",
          {"- app/m.py:2  t = importlib.import_module(\".till\", __package__)\n"});
}

// The package brings it, and no import of this file says so.
TEST_F(EngineMcpMoveTold, AModuleThatIsUsedThroughItsPackage) {
    moves({{"app/__init__.py", "from .till import open\n"},
           {"app/core/__init__.py", ""},
           {"app/till.py", "def open():\n    return 1\n"},
           {"by_name.py", "import app.till\n\napp.till.open()\n"},
           {"main.py", "import app\n\napp.till.open()\n"}},
          "app/till.py", "app/core/till.py", {"- main.py:3  app.till.open()\n"},
          {"- by_name.py", "- main.py:1"});
}

TEST_F(EngineMcpMoveTold, AWordIsNoDirectoryUnlessItIsQuoted) {
    moves({{"store/a.py", "VAL = 1\n"},
           {"docs/use.md", "To store it is easy.\nIt is in `store`.\nLook at store/a.py first.\n"}},
          "store", "shop",
          {"- docs/use.md:2  It is in `store`.\n", "- docs/use.md:3  Look at store/a.py first.\n"},
          {"- docs/use.md:1"});
}

// Its declarations are of it: who imports the one reads the other.
TEST_F(EngineMcpMoveTold, TheDeclarationsOfAModuleGoAlong) {
    const auto told =
        moves({{"src/till.js", kTill},
               {"src/till.d.ts", "export const till: number;\n"},
               {"src/main.js", "import { till } from \"./till.js\";\n"},
               {"src/typed.ts", "import { till } from \"./till\";\nimport \"./till.js\";\n"}},
              "src/till.js", "src/lib/desk.js", {"with it, as its declarations: src/till.d.ts\n"});
    expect_all(
        {{"src/lib/desk.js", kTill},
         {"src/lib/desk.d.ts", "export const till: number;\n"},
         {"src/main.js", "import { till } from \"./lib/desk.js\";\n"},
         {"src/typed.ts", "import { till } from \"./lib/desk\";\nimport \"./lib/desk.js\";\n"}},
        told);
}

class EngineMcpMoveNever : public ulsp::test::FileMoves {
protected:
    void refuses(const std::map<std::string, std::string>& files, const std::string& from,
                 const std::string& to, const std::string& told) {
        write_only(files);
        start();
        const auto r = move(from, to, kApply);
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find(told), std::string::npos) << r.text;
        expect_all(files, r.text);
    }
};

TEST_F(EngineMcpMoveNever, TheDeclarationsWithoutTheModule) {
    refuses({{"src/till.js", kTill},
             {"src/till.d.ts", "export const till: number;\n"},
             {"src/main.js", "import { till } from \"./till.js\";\n"}},
            "src/till.d.ts", "src/lib/till.d.ts",
            "src/till.d.ts has the declarations of src/till.js, which stays");
}

TEST_F(EngineMcpMoveNever, ANameThatThePackageForbids) {
    refuses({{"packages/a/package.json",
              R"({"name":"@acme/a","exports":{"./internal/*":null,"./*":"./src/*.ts"}})"},
             {"packages/a/src/till.ts", kTill},
             {"packages/b/package.json", R"({"name":"@acme/b"})"},
             {"packages/b/main.ts", "import { till } from \"@acme/a/till\";\n"}},
            "packages/a/src/till.ts", "packages/a/src/internal/desk.ts",
            "- packages/b/main.ts:1  import { till } from \"@acme/a/till\";\n  no path that leads "
            "to packages/a/src/internal/desk.ts from here is certain\n");
}

// `import time` is Python's, whatever stands beside.
TEST_F(EngineMcpMoveNever, AModuleOfPythonsLibrary) {
    refuses({{"till.py", "VAL = 1\n"}, {"main.py", "import till\nprint(till.VAL)\n"}}, "till.py",
            "./time.py", "`time` is a module of Python's own library");
}

} // namespace
