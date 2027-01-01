// What `rename` of a path names and does not write: the places that say the path and are no import,
// by a name of its package, in parts that are joined when the code runs, or through a link.
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

constexpr auto kApply = R"(,"apply":true)";
constexpr auto kPython = "K = 3\n\n\ndef open():\n    return K\n";
constexpr auto kScript = "export const K = 3;\n";

struct Mentions {
    std::string test;
    std::string from;
    std::string to;
    std::map<std::string, std::string> files;
    std::vector<std::string> told; // lines of the answer
    std::vector<std::string> untold = {};
};

std::ostream& operator<<(std::ostream& out, const Mentions& c) {
    return out << c.test;
}

class EngineMcpMoveMentions : public ulsp::test::FileMoves,
                              public ::testing::WithParamInterface<Mentions> {};

TEST_P(EngineMcpMoveMentions, AreToldAndLeft) {
    const auto& c = GetParam();
    write_only(c.files);
    start();
    const auto r = move(c.from, c.to, kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    for (const auto& told : c.told) {
        EXPECT_NE(r.text.find(told), std::string::npos) << told << "\n" << r.text;
    }
    for (const auto& untold : c.untold) {
        EXPECT_EQ(r.text.find(untold), std::string::npos) << untold << "\n" << r.text;
    }
}

const Mentions kCases[] = {
    // The import below it is written anew, and gives `app` no `till`.
    {.test = "PythonThroughItsPackageBesideAnImportOfIt",
     .from = "app/till.py",
     .to = "app/desk/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/till.py", kPython},
               {"app/o.py", "Z = 1\n"},
               {"as.py", "import app\nimport app.till as t\nprint(app.till.K, t.K)\n"},
               {"from.py", "import app.o\nfrom app.till import K\nprint(app.till.K, app.o.Z)\n"},
               {"called.py", "import app as a\nimport app.till\nprint(a.till.K)\n"},
               {"up.py", "from app import till\nprint(till.K)\n"},
               {"whole.py", "import app.till\n\n\ndef f(app):\n    return app.till\n"}},
     .told = {"- as.py:3  print(app.till.K, t.K)\n", "- from.py:3  print(app.till.K, app.o.Z)\n",
              "- called.py:3  print(a.till.K)\n"},
     .untold = {"- as.py:1", "- as.py:2", "- from.py:1", "- up.py", "- whole.py"}},
    {.test = "PythonThroughAPackageOfAPackage",
     .from = "app/core/till.py",
     .to = "app/desk/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/core/__init__.py", ""},
               {"app/core/till.py", kPython},
               {"app/near.py", "from . import core\nprint(core.till.K)\n"},
               {"far.py", "from app import core as c\nimport app as a\n"
                          "print(c.till.K)\nprint(a.core.till.K)\nprint(c.other)\n"}},
     .told = {"- app/near.py:2  print(core.till.K)\n", "- far.py:3  print(c.till.K)\n",
              "- far.py:4  print(a.core.till.K)\n"},
     .untold = {"- far.py:5"}},
    {.test = "PythonNamesInADirectoryThatMoves",
     .from = "shop",
     .to = "desk",
     .files = {{"shop/__init__.py", ""},
               {"shop/till.py", kPython},
               {"conf.py",
                "APPS = [\n    \"shop.till.open\",\n    \"shop.json\",\n    \"shop\",\n]\n"},
               {"tests/test_a.py", "with patch(\"shop.till.open\"):\n    pass\n"
                                   "shop.route()\n"}},
     .told = {"- conf.py:2  \"shop.till.open\",\n", "- conf.py:4  \"shop\",\n",
              "- tests/test_a.py:1  with patch(\"shop.till.open\"):\n"},
     .untold = {"- conf.py:3", "- tests/test_a.py:3"}},
    {.test = "PythonRelativeToAPackageThatIsNamed",
     .from = "app/till.py",
     .to = "app/desk/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/till.py", kPython},
               {"main.py", "import importlib\na = importlib.import_module(\".till\", \"app\")\n"
                           "b = importlib.import_module('..till', package='app.core')\n"
                           "c = importlib.import_module('.till', 'web')\n"
                           "d = importlib.import_module('.till', package = 'app')\n"}},
     .told = {"- main.py:2  a =", "- main.py:3  b =", "- main.py:5  d ="},
     .untold = {"- main.py:4"}},
    // One word is a module only to who loads one by it.
    {.test = "PythonAtTheTop",
     .from = "src/till.py",
     .to = "src/desk.py",
     .files = {{"src/till.py", kPython},
               {"main.py", "import importlib\na = importlib.import_module('till')\n"
                           "b = __import__( \"till.open\" )\nc = 'till'\n"
                           "with patch(\"till.open\"):\n    d = {'till': 1}\n"
                           "e = importlib.import_module ('till')\n"}},
     .told = {"- main.py:2  a =", "- main.py:3  b =", "- main.py:5  with", "- main.py:7  e ="},
     .untold = {"- main.py:4", "- main.py:6"}},
    {.test = "PythonMadeWhenItRuns",
     .from = "app/till.py",
     .to = "app/desk/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/till.py", kPython},
               {"main.py",
                "a = import_module(f'app.{n}')\nb = import_module('app.' + n)\n"
                "c = import_module('app.%s' % n)\nd = import_module(\"app.{}\".format(n))\n"
                "e = open('app/' + n)\nf = open(f\"app/{n}.py\")\n"
                "g = import_module(f'web.{n}')\nh = open(f\"app/{n}.json\")\n"
                "i = '.' + n\nj = '/' + n\nk = \"app.\"\n"}},
     .told = {"- main.py:1  a", "- main.py:2  b", "- main.py:3  c", "- main.py:4  d",
              "- main.py:5  e", "- main.py:6  f"},
     .untold = {"- main.py:7", "- main.py:8", "- main.py:9", "- main.py:10", "- main.py:11"}},
    {.test = "AScriptMadeWhenItRuns",
     .from = "src/till.ts",
     .to = "lib/till.ts",
     .files = {{"src/till.ts", kScript},
               {"src/near.ts", "const a = await import('./' + n);\nconst b = '/' + n;\n"},
               {"main.ts", "const a = await import('./src/' + n);\n"
                           "const b = await import('./src/' + n + '.ts');\n"
                           "const c = require(__dirname + '/src/' + n);\n"
                           "const d = require(`${__dirname}/src/${n}`);\n"
                           "const e = import.meta.glob('./src/*.ts');\n"
                           "const f = import.meta.glob('./src/*.css');\n"
                           "const g = './src/';\nconst h = './web/' + n;\n"}},
     .told = {"- src/near.ts:1  const a", "- main.ts:1  const a", "- main.ts:2  const b",
              "- main.ts:3  const c", "- main.ts:4  const d", "- main.ts:5  const e"},
     .untold = {"- src/near.ts:2", "- main.ts:6", "- main.ts:7", "- main.ts:8"}},
    {.test = "AnObjectInWhatIsPutIn",
     .from = "locales/en.js",
     .to = "locales/english.js",
     .files = {{"locales/en.js", kScript},
               {"main.js", "const a = import(`./locales/${pick({ name: key })}.js`);\n"
                           "const b = import(`./locales/${pick({ name: key })}.json`);\n"
                           "const c = import(`./locales/${pick(\"}\")}.js`);\n"
                           "const d = import(`./locales/${pick(\"}\")}.json`);\n"
                           "const e = import(`./locales/${pick('{\\'')}.js`);\n"}},
     .told = {"- main.js:1  const a", "- main.js:3  const c", "- main.js:5  const e"},
     .untold = {"- main.js:2", "- main.js:4"}},
    {.test = "WhatIsPutInGoesOverLines",
     .from = "locales/en.js",
     .to = "locales/english.js",
     .files = {{"locales/en.js", kScript},
               {"main.js", "const a = import(`./locales/${\nname\n}.js`);\n"
                           "const b = import(`./locales/${\nname\n}.json`);\n"}},
     .told = {"- main.js:1  const a"},
     .untold = {"- main.js:4"}},
    // Below its directory it is said without a word of that.
    {.test = "TheEntryOfADirectoryByItsOwnName",
     .from = "src/shop/index.ts",
     .to = "src/desk/index.ts",
     .files = {{"src/shop/index.ts", kScript},
               {"src/shop/guide.md", "See [it](./index.ts).\nAn index is a list.\n"},
               {"src/shop/deep/a.ts", "vi.mock('../index');\nfor (const index of all) {}\n"},
               {"src/other.md", "See [this](./index.ts).\n"}},
     .told = {"- src/shop/guide.md:1  See [it]", "- src/shop/deep/a.ts:1  vi.mock"},
     .untold = {"- src/shop/guide.md:2", "- src/shop/deep/a.ts:2", "- src/other.md"}},
    {.test = "ADirectoryThatAScriptLooksInto",
     .from = "src/en",
     .to = "src/english",
     .files = {{"src/en/index.ts", kScript},
               {"main.ts", "const a = await import(`./src/${n}`);\n"
                           "const b = await import(`./src/${n}/index.ts`);\n"
                           "const c = await import(`./src/${n}.ts`);\n"}},
     .told = {"- main.ts:1  const a", "- main.ts:2  const b"},
     .untold = {"- main.ts:3"}},
    {.test = "Ruby",
     .from = "src/till.rb",
     .to = "lib/till.rb",
     .files = {{"src/till.rb", "K = 3\n"},
               {"main.rb", "require_relative \"src/#{n}\"\nrequire_relative 'src/' + n\n"
                           "Dir[File.join(__dir__, 'src/*.rb')].each { |f| require f }\n"
                           "Dir[\"#{__dir__}/src/*.rb\"].each { |f| require f }\n"
                           "require File.expand_path('../src/till', __FILE__)\n"
                           "require File.expand_path('../src/till', dir)\n"}},
     .told = {"- main.rb:1", "- main.rb:2", "- main.rb:3", "- main.rb:4", "- main.rb:5"},
     .untold = {"- main.rb:6"}},
    {.test = "Php",
     .from = "src/till.php",
     .to = "lib/till.php",
     .files = {{"src/till.php", "<?php\nconst K = 3;\n"},
               {"main.php", "<?php\nrequire \"$d/src/till.php\";\nrequire \"src/$name.php\";\n"
                            "require 'src/' . $name;\nrequire \"src/{$name}.php\";\n"}},
     .told = {"- main.php:2", "- main.php:3", "- main.php:4", "- main.php:5"}},
    // What is no `require` of the plugin's, by the module's name.
    {.test = "LuaByTheNameOfTheModule",
     .from = "lua/app/till.lua",
     .to = "lua/app/desk/till.lua",
     .files = {{"lua/app/till.lua", "return { K = 3 }\n"},
               {"init.lua", "local a = package.loaded[\"app.till\"]\nlocal b = load(\"app.till\")\n"
                            "local c = require(\"app.\" .. name)\nlocal d = app.till\n"
                            "local ok, e = xpcall(require, print, \"app.till\")\n"},
               {"README.md", "Call `require(\"app.till\").setup()`.\n"}},
     .told = {"- init.lua:1  local a", "- init.lua:2  local b", "- init.lua:3  local c",
              "- init.lua:5  local ok", "- README.md:1"},
     .untold = {"- init.lua:4"}},
    // It is written with the include below it, and is no more to look at.
    {.test = "NotWhatIsWrittenWithAnImport",
     .from = "src/till.h",
     .to = "src/desk/till.h",
     .files = {{"src/till.h", "int till_open(void);\n"},
               {"main.c", "#if __has_include(\"src/till.h\")\n#include \"src/till.h\"\n#endif\n"}},
     .told = {"1 file moved, 2 edits in 1 file"},
     .untold = {"- main.c"}},
    // No include says what it asks for, in quotes or in brackets.
    {.test = "AHeaderThatIsOnlyAskedFor",
     .from = "src/till.h",
     .to = "src/desk.h",
     .files = {{"compile_commands.json", R"([{"file":"app/a.c","command":"cc -Isrc -c app/a.c"},)"
                                         R"({"file":"app/b.c","command":"cc -Isrc -c app/b.c"}])"},
               {"src/till.h", "int till_open(void);\n"},
               {"app/till.hpp", "int other(void);\n"},
               {"app/a.c", "#if __has_include(\"till.h\")\n#define HAS_TILL 1\n#endif\n"
                           "#if __has_include(\"till.hpp\")\n#endif\n"},
               {"app/b.c", "#if __has_include(<till.h>)\n#define HAS_TILL 1\n#endif\n"}},
     .told = {"- app/a.c:1  #if __has_include(\"till.h\")\n",
              "- app/b.c:1  #if __has_include(<till.h>)\n"},
     .untold = {"- app/a.c:4"}},
    {.test = "AModuleOfADirectoryThatIsMockedByAnAlias",
     .from = "src/shop",
     .to = "src/desk",
     .files = {{"tsconfig.json", R"({"compilerOptions":{"paths":{"@/*":["./src/*"]}}})"},
               {"src/shop/open.ts", kScript},
               {"tests/a.ts", "vi.mock('@/shop/open');\n"}},
     .told = {"- tests/a.ts:1  vi.mock('@/shop/open');\n"}},
};

INSTANTIATE_TEST_SUITE_P(Cases, EngineMcpMoveMentions, ::testing::ValuesIn(kCases),
                         [](const auto& c) { return c.param.test; });

class EngineMcpMoveLinked : public ulsp::test::FileMoves {};

// Every place has to be known, however many there are.
TEST_F(EngineMcpMoveLinked, EveryMentionIsNamed) {
    std::map<std::string, std::string> files{{"src/till.ts", kScript}};
    for (int i = 10; i < 70; ++i) {
        files["m" + std::to_string(i) + ".ts"] = "vi.mock('./src/till');\nvi.mock('./src/till');\n";
    }
    write_only(files);
    start();
    const auto r = move("src/till.ts", "src/desk.ts", kApply);
    EXPECT_NE(r.text.find("written elsewhere, by no import, and not changed (120):\n"
                          "- m10.ts:1  vi.mock('./src/till');\n"),
              std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("\n- and by path: m20.ts:1,2 m21.ts:1,2 "), std::string::npos) << r.text;
    EXPECT_NE(r.text.find(" m69.ts:1,2\n"), std::string::npos) << r.text;
    EXPECT_EQ(r.text.find(" more"), std::string::npos) << r.text;
}

TEST_F(EngineMcpMoveLinked, AsManyAsThereIsRoomForAndHowToFindTheRest) {
    std::map<std::string, std::string> files{{"src/till.ts", kScript}};
    std::string many;
    for (int i = 0; i < 3000; ++i) {
        many += "vi.mock('./src/till');\n";
    }
    files["many.ts"] = many;
    write_only(files);
    start();
    const auto r = move("src/till.ts", "src/desk.ts", kApply);
    EXPECT_NE(r.text.find("and not changed (3000):\n"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find(" more: a text search for `till`, as a word, finds each"),
              std::string::npos)
        << r.text;
}

#if !defined(_WIN32)
// The link still leads to common/, and the file is there no more. No spelling is written: the
// index follows no link, so nothing here would find the file by it.
TEST_F(EngineMcpMoveLinked, AnImportThroughALinkToItsDirectory) {
    const std::map<std::string, std::string> files{
        {"common/till.ts", kScript},
        {"common/till.py", kPython},
        {"main.ts", "import { K } from './shared/till';\n"},
        {"app/deep/a.ts", "import { K } from '../shared/till.js';\n"},
        {"main.py", "from app.shared.till import K\n"},
        {"mocked.ts", "vi.mock('./shared/till');\n"}};
    write_only(files);
    ulsp::test::fs::create_directory_symlink("common", repo() / "shared");
    ulsp::test::fs::create_directory_symlink("../common", repo() / "app/shared");
    start();
    const auto script = move("common/till.ts", "common/desk/till.ts", kApply);
    EXPECT_TRUE(script.text.starts_with("status: refused\n")) << script.text;
    const std::string why = "  it leads to common/till.ts through a symbolic link";
    EXPECT_NE(script.text.find("- main.ts:1  import { K } from './shared/till';\n" + why),
              std::string::npos)
        << script.text;
    EXPECT_NE(script.text.find("- app/deep/a.ts:1  import { K } from '../shared/till.js';\n" + why),
              std::string::npos)
        << script.text;
    EXPECT_NE(script.text.find("- mocked.ts:1  vi.mock('./shared/till');\n"), std::string::npos)
        << script.text;
    const auto python = move("common/till.py", "common/desk.py", kApply);
    EXPECT_NE(python.text.find("- main.py:1  from app.shared.till import K\n"
                               "  it leads to common/till.py through a symbolic link"),
              std::string::npos)
        << python.text;
    expect_all(files, python.text);
}

// Its target is absolute, and has a way in it that goes back.
TEST_F(EngineMcpMoveLinked, ALinkToTheFileThatMoves) {
    write_only({{"common/till.ts", kScript}, {"app/a.ts", "export {};\n"}});
    const auto root = ulsp::test::fs::canonical(repo());
    ulsp::test::fs::create_symlink(root / "app/../common/till.ts", repo() / "till.ts");
    start();
    const auto r = move("common/till.ts", "common/desk.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(r.text.find("- till.ts  a symbolic link to "), std::string::npos) << r.text;
}

// `pivot/..` is where `pivot` leads to and one up, sub/, and not the directory that it is in.
TEST_F(EngineMcpMoveLinked, ALinkThatGoesUpFromWhereAnotherLeads) {
    write_only({{"sub/clock.ts", kScript}, {"sub/inner/a.ts", "export {};\n"}});
    ulsp::test::fs::create_directory_symlink("sub/inner", repo() / "pivot");
    ulsp::test::fs::create_symlink("pivot/../clock.ts", repo() / "time.ts");
    start();
    const auto r = move("sub/clock.ts", "sub/watch.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(r.text.find("- time.ts  a symbolic link to pivot/../clock.ts\n"), std::string::npos)
        << r.text;
}

// As many as are followed, and not one less.
TEST_F(EngineMcpMoveLinked, AnImportThroughLinksThatLeadToLinks) {
    write_only({{"common/till.ts", kScript}, {"main.ts", "import { K } from './l1/till';\n"}});
    for (int i = 1; i <= 8; ++i) {
        ulsp::test::fs::create_directory_symlink(i == 8 ? "common" : "l" + std::to_string(i + 1),
                                                 repo() / ("l" + std::to_string(i)));
    }
    start();
    const auto r = move("common/till.ts", "common/desk.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("  it leads to common/till.ts through a symbolic link"),
              std::string::npos)
        << r.text;
}

// The link breaks, and all that goes through it is right again once that is made anew.
TEST_F(EngineMcpMoveLinked, ALinkToTheDirectoryThatMoves) {
    write_only({{"common/till.ts", kScript}, {"main.ts", "import { K } from './shared/till';\n"}});
    ulsp::test::fs::create_directory_symlink("common", repo() / "shared");
    start();
    const auto r = move("common", "lib/common", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(r.text.find("- shared  a symbolic link to common\n"), std::string::npos) << r.text;
}
#endif

} // namespace
