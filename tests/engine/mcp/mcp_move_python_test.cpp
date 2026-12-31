// `rename` of a Python module: `from app import till` names a file that no text search for its path
// finds, and `import app.till` is said again wherever the module is used.
#include "moved_files.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::test::MovedFiles;
using EngineMcpMovePython = ulsp::test::MovedFilesTest;

constexpr auto kTill = "def open():\n    return 1\n";

const MovedFiles kCases[] = {
    {.test = "EveryFormOfAnImport",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/core/__init__.py", ""},
               {"app/till.py", kTill},
               {"app/a.py", "from .till import open\n"},
               {"app/b.py", "from . import till\n\ntill.open()\n"},
               {"app/c.py", "from app.till import open as shut\n"},
               {"app/d.py", "from app import till as desk\n\ndesk.open()\n"},
               {"app/e.py", "import app.till as desk\n\ndesk.open()\n"},
               {"app/core/f.py", "from ..till import open\n"}},
     .after = {{"app/a.py", "from .core.till import open\n"},
               {"app/b.py", "from .core import till\n\ntill.open()\n"},
               {"app/c.py", "from app.core.till import open as shut\n"},
               {"app/d.py", "from app.core import till as desk\n\ndesk.open()\n"},
               {"app/e.py", "import app.core.till as desk\n\ndesk.open()\n"},
               {"app/core/f.py", "from .till import open\n"}}},
    {.test = "ANewNameLeavesTheCodeBelowAsItIs",
     .from = "app/till.py",
     .to = "app/desk.py",
     .files = {{"app/__init__.py", ""},
               {"app/till.py", kTill},
               {"app/b.py", "from . import till\n\ntill.open()\n"},
               {"app/d.py", "from app import till as t\n"},
               {"main.py", "from app import till\n\ntill.open()\n"}},
     .after = {{"app/b.py", "from . import desk as till\n\ntill.open()\n"},
               {"app/d.py", "from app import desk as t\n"},
               {"main.py", "from app import desk as till\n\ntill.open()\n"}},
     .back = false},
    {.test = "ADottedImportAndWhatIsSaidByIt",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/core/__init__.py", ""},
               {"app/lamp.py", kTill},
               {"app/till.py", kTill},
               {"main.py", "import app.till\nimport app.lamp\n\n\ndef run():\n"
                           "    app.till.open()\n    app.lamp.open()\n"
                           "    return \"app.till is a word\"\n\n\n"
                           "def other(app):\n    return app.till\n"}},
     .after = {{"main.py", "import app.core.till\nimport app.lamp\n\n\ndef run():\n"
                           "    app.core.till.open()\n    app.lamp.open()\n"
                           "    return \"app.till is a word\"\n\n\n"
                           "def other(app):\n    return app.till\n"}},
     .told = {"- main.py:8  return \"app.till is a word\"\n"}},
    // Python looks for the directory first, and never gets to the file.
    {.test = "APackageBesideAFileOfItsName",
     .from = "app/till",
     .to = "app/desk",
     .files = {{"app/__init__.py", ""},
               {"app/till.py", "SHUT = 1\n"},
               {"app/till/__init__.py", kTill},
               {"app/a.py", "from .till import open\n"},
               {"main.py", "from app import till\nimport app.till as t\n"}},
     .after = {{"app/a.py", "from .desk import open\n"},
               {"main.py", "from app import desk as till\nimport app.desk as t\n"}},
     .back = false},
    {.test = "AFileBesideAPackageOfItsName",
     .from = "app/till.py",
     .to = "app/desk.py",
     .files = {{"app/__init__.py", ""},
               {"app/till.py", "SHUT = 1\n"},
               {"app/till/__init__.py", kTill},
               {"app/a.py", "from .till import open\n"},
               {"main.py", "from app import till\nimport app.till as t\n"}},
     .after = {}},
    // No import says the directories above the one that Python searches.
    {.test = "BelowADirectoryThatNoImportCanSay",
     .from = "apps/my-api/app/till.py",
     .to = "apps/my-api/app/core/till.py",
     .files = {{"apps/my-api/app/__init__.py", ""},
               {"apps/my-api/app/core/__init__.py", ""},
               {"apps/my-api/app/till.py", kTill},
               {"apps/my-api/app/a.py", "from .till import open\n"},
               {"apps/my-api/run.py", "from app.till import open\n"}},
     .after = {{"apps/my-api/app/a.py", "from .core.till import open\n"},
               {"apps/my-api/run.py", "from app.core.till import open\n"}}},
    {.test = "ANameThatThePackageGivesIsNoFile",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", "from .till import till\n"},
               {"app/core/__init__.py", ""},
               {"app/till.py", "def till():\n    return 1\n"},
               {"main.py", "from app import till\n\ntill()\n"}},
     .after = {{"app/__init__.py", "from .core.till import till\n"}}},
    // The package takes the module itself, which is no name of its own: it is the file.
    {.test = "AModuleThatItsPackageImports",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", "from . import till\nfrom .till import open\n"},
               {"app/core/__init__.py", ""},
               {"app/till.py", kTill},
               {"main.py", "from app import till\nfrom app import open\n"}},
     .after = {{"app/__init__.py", "from .core import till\nfrom .core.till import open\n"},
               {"main.py", "from app.core import till\nfrom app import open\n"}}},
    {.test = "AModuleThatItsPackageImportsByItsName",
     .from = "app/till.py",
     .to = "app/desk.py",
     .files = {{"app/__init__.py", "from app import lamp, till\n"},
               {"app/lamp.py", kTill},
               {"app/till.py", kTill},
               {"main.py", "from app import till\n\ntill.open()\n"}},
     .after = {{"app/__init__.py", "from app import lamp, desk as till\n"},
               {"main.py", "from app import desk as till\n\ntill.open()\n"}},
     .back = false},
    {.test = "APackageThatImportsItsOwnModule",
     .from = "app/desk",
     .to = "app/shop",
     .files = {{"app/__init__.py", ""},
               {"app/desk/__init__.py", "from . import till\n"},
               {"app/desk/till.py", kTill},
               {"main.py", "from app.desk import till\n"}},
     .after = {{"main.py", "from app.shop import till\n"}}},
    {.test = "ANameThatThePackageGivesAnotherModule",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", "from . import lamp as till\n"},
               {"app/core/__init__.py", ""},
               {"app/lamp.py", kTill},
               {"app/till.py", kTill},
               {"main.py", "from app import till\n"}},
     .after = {}},
    {.test = "ANameThatThePackageGivesBesideOneThatMoves",
     .from = "app/lamp.py",
     .to = "app/core/lamp.py",
     .files = {{"app/__init__.py", "from .till import till\n"},
               {"app/core/__init__.py", ""},
               {"app/lamp.py", kTill},
               {"app/till.py", "def till():\n    return 1\n"},
               {"main.py", "from app import till, lamp\n"}},
     .after = {{"main.py", "from app import till\nfrom app.core import lamp\n"}},
     .back = false},
    // It took a name that the package has not, and takes the module then.
    {.test = "ANameThatIsWrittenAheadOfTheMove",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/core/__init__.py", ""},
               {"app/till.py", kTill},
               {"main.py", "from app.core import till\n"}},
     .after = {},
     .back = false},
    // It may be the file itself, and is the library as a rule: `import client as aiohttp` would
    // take that away.
    {.test = "AFileThatIsCalledAsTheLibraryItImports",
     .from = "tools/aiohttp.py",
     .to = "tools/client.py",
     .files = {{"tools/aiohttp.py", "import aiohttp\n\n\ndef get():\n    return aiohttp.get()\n"}},
     .after = {},
     .told = {"imports that nothing here can place, and that may be of it (1):\n"
              "- tools/aiohttp.py:1  import aiohttp\n"}},
    // What a type checker reads for the module goes where that goes.
    {.test = "ItsStubGoesAlong",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/core/__init__.py", ""},
               {"app/lamp.py", "class Lamp: ...\n"},
               {"app/till.py", kTill},
               {"app/till.pyi", "from .lamp import Lamp\n\ndef open() -> int: ...\n"},
               {"main.py", "from app.till import open\n"}},
     .after = {{"app/till.pyi", ""}, // it is gone
               {"app/core/till.pyi", "from ..lamp import Lamp\n\ndef open() -> int: ...\n"},
               {"main.py", "from app.core.till import open\n"}},
     .told = {"with it, as its declarations: app/till.pyi\n"}},
    {.test = "WhatAMovedModuleImports",
     .from = "app/till.py",
     .to = "app/core/desk.py",
     .files = {{"app/__init__.py", ""},
               {"app/core/__init__.py", ""},
               {"app/core/base.py", kTill},
               {"app/lamp.py", kTill},
               {"app/till.py", "import os\nfrom . import lamp\nfrom .lamp import open\n"
                               "from .core.base import open as base\nfrom .gen import made\n"
                               "from app.lamp import open as lit\n"}},
     .after = {{"app/core/desk.py", "import os\nfrom .. import lamp\nfrom ..lamp import open\n"
                                    "from .base import open as base\nfrom ..gen import made\n"
                                    "from app.lamp import open as lit\n"}}},
    {.test = "AProjectInADirectoryOfItsOwn",
     .from = "backend/app/till.py",
     .to = "backend/app/core/till.py",
     .files = {{"backend/app/__init__.py", ""},
               {"backend/app/core/__init__.py", ""},
               {"backend/app/till.py", kTill},
               {"backend/tests/test_till.py", "from app.till import open\n"}},
     .after = {{"backend/tests/test_till.py", "from app.core.till import open\n"}}},
    {.test = "AScriptAndTheModuleBesideIt",
     .from = "tools/helper.py",
     .to = "tools/lib/helper.py",
     .files = {{"tools/helper.py", kTill}, {"tools/run.py", "import helper\n\nhelper.open()\n"}},
     .after = {{"tools/run.py", "import lib.helper as helper\n\nhelper.open()\n"}},
     .back = false},
    // Beside the file that imports it, or above, it is found by its bare name when that one is run
    // as a script, and by nobody else.
    {.test = "AModuleThatComesBesideWhoImportsIt",
     .from = "config.py",
     .to = "app/config.py",
     .files = {{"config.py", "K = 3\n"},
               {"app/__init__.py", ""},
               {"app/server.py", "import config\n\nV = config.K\n"},
               {"app/shop.py", "from config import K\n"},
               {"app/deep/a.py", "import config as c\n"},
               {"main.py", "import config\nfrom app.server import V\n"}},
     .after = {{"app/server.py", "import app.config as config\n\nV = config.K\n"},
               {"app/shop.py", "from app.config import K\n"},
               {"app/deep/a.py", "import app.config as c\n"},
               {"main.py", "import app.config as config\nfrom app.server import V\n"}},
     .back = false},
    {.test = "APackageThatComesBesideWhoImportsIt",
     .from = "conf",
     .to = "app/conf",
     .files = {{"conf/__init__.py", ""},
               {"conf/k.py", "K = 3\n"},
               {"app/__init__.py", ""},
               {"app/server.py", "from conf.k import K\nfrom conf import k\n"}},
     .after = {{"app/server.py", "from app.conf.k import K\nfrom app.conf import k\n"}},
     .back = false}, // a bare `conf` is asked about
    // As `shop` it is found by who starts the program in services/ alone.
    {.test = "APackageThatImportsItselfFromTheRoot",
     .from = "shop",
     .to = "services/shop",
     .files = {{"shop/__init__.py", ""},
               {"shop/store.py", "K = 3\n"},
               {"shop/till.py", "from shop.store import K\n"},
               {"main.py", "from shop.till import K\n"}},
     .after = {{"services/shop/till.py", "from services.shop.store import K\n"},
               {"main.py", "from services.shop.till import K\n"}},
     .back = false},
    // It never was found from the root.
    {.test = "APackageThatGoesWithTheDirectoryItIsFoundFrom",
     .from = "backend/app",
     .to = "services/app",
     .files = {{"backend/app/__init__.py", ""},
               {"backend/app/store.py", "K = 3\n"},
               {"backend/app/till.py", "from app.store import K\n"}},
     .after = {}},
    {.test = "ASourceDirectoryThatTheProjectNames",
     .from = "shop",
     .to = "src/shop",
     .files = {{"pyproject.toml", "[tool.setuptools.packages.find]\nwhere = [\"src\"]\n"},
               {"shop/__init__.py", ""},
               {"shop/store.py", "K = 3\n"},
               {"shop/till.py", "from shop.store import K\n"},
               {"tests/test_till.py", "from shop.till import K\n"}},
     .after = {},
     .back = false},
    // One statement loads the module, and a name for its package leads to it anywhere.
    {.test = "TheSameImportInTwoFunctions",
     .from = "app/till.py",
     .to = "shop/till.py",
     .files = {{"app/till.py", kTill},
               {"main.py", "def a():\n    import app.till\n\n    app.till.open()\n\n\n"
                           "def b():\n    import app.till\n\n    app.till.open()\n"}},
     .after = {{"main.py", "def a():\n    import shop.till\n\n    shop.till.open()\n\n\n"
                           "def b():\n    import shop.till\n\n    shop.till.open()\n"}}},
    {.test = "APackageThatAFunctionImportsAgain",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/core/__init__.py", ""},
               {"app/till.py", kTill},
               {"main.py", "import app.till\n\n\ndef run():\n    import app\n\n"
                           "    return app.till.open()\n"}},
     .after = {{"main.py", "import app.core.till\n\n\ndef run():\n    import app\n\n"
                           "    return app.core.till.open()\n"}}},
    {.test = "APackage",
     .from = "app/desk",
     .to = "app/shop/desk",
     .files = {{"app/__init__.py", ""},
               {"app/shop/__init__.py", ""},
               {"app/lamp.py", kTill},
               {"app/desk/__init__.py", "from .till import open\n"},
               {"app/desk/till.py", "from ..lamp import open as lit\n\n\ndef open():\n    lit()\n"},
               {"main.py", "from app import desk\nfrom app.desk import till\n"
                           "from app.desk.till import open\n"}},
     .after = {{"app/shop/desk/till.py",
                "from ...lamp import open as lit\n\n\ndef open():\n    lit()\n"},
               {"main.py", "from app.shop import desk\nfrom app.shop.desk import till\n"
                           "from app.shop.desk.till import open\n"}}},
    {.test = "BlanksAroundTheDotsOfAUse",
     .from = "app/till.py",
     .to = "app/desk.py",
     .files = {{"app/__init__.py", ""},
               {"app/till.py", kTill},
               {"main.py", "import app.till\n\napp . till.open()\n"
                           "x = (app\n     .till\n     .open())\n"}},
     .after = {{"main.py", "import app.desk\n\napp.desk.open()\nx = (app.desk\n     .open())\n"}},
     .back = false},
    // `time` alone is Python's own. Behind a package's name it is that package's.
    {.test = "ANameOfPythonsLibraryInAPackage",
     .from = "app/till.py",
     .to = "app/time.py",
     .files = {{"app/__init__.py", ""},
               {"app/till.py", kTill},
               {"app/a.py", "from .till import open\n"},
               {"main.py", "from app.till import open\nimport app.till as t\n"}},
     .after = {{"app/a.py", "from .time import open\n"},
               {"main.py", "from app.time import open\nimport app.time as t\n"}}},
    {.test = "AStringThatNamesTheModuleIsTold",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/core/__init__.py", ""},
               {"app/till.py", kTill},
               {"tests/test_app.py", "from unittest.mock import patch\n\n"
                                     "with patch(\"app.till.open\"):\n    pass\n"}},
     .after = {},
     .told = {"- tests/test_app.py:3  with patch(\"app.till.open\"):\n"}},
};

TEST_P(EngineMcpMovePython, EveryImportFollowsTheModule) {
    moves_there_and_back(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Cases, EngineMcpMovePython, ::testing::ValuesIn(kCases),
                         [](const auto& c) { return c.param.test; });

class EngineMcpMovePythonOpen : public ulsp::test::FileMoves {
protected:
    void refuses(const std::map<std::string, std::string>& files, const std::string& from,
                 const std::string& to, const std::string& told) {
        write_all(files);
        start();
        const auto r = move(from, to, R"(,"apply":true)");
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find(told), std::string::npos) << r.text;
        expect_all(files, r.text);
    }
};

// `import helper` finds it because both stand in one directory: elsewhere nothing says that Python
// looks there.
TEST_F(EngineMcpMovePythonOpen, AScriptThatLeavesTheModulesBesideIt) {
    refuses({{"tools/helper.py", kTill}, {"tools/run.py", "import helper\n\nhelper.open()\n"}},
            "tools/run.py", "scripts/run.py", "- tools/run.py:1  import helper\n");
}

TEST_F(EngineMcpMovePythonOpen, AModuleThatNoImportCanSay) {
    refuses(
        {{"app/__init__.py", ""}, {"app/till.py", kTill}, {"main.py", "import app.till as t\n"}},
        "app/till.py", "app/my-till.py", "is no name that Python can import");
}

// The parser knows which letters a name has, and the new text is read before it is written.
TEST_F(EngineMcpMovePythonOpen, AModuleCalledWithASignThatIsNoLetter) {
    refuses({{"app/__init__.py", ""},
             {"app/till.py", kTill},
             {"app/a.py", "from .till import open\n"},
             {"main.py", "from app import till\n"}},
            "app/till.py", "app/\xF0\x9F\x8D\x8E.py",
            "- app/a.py:1  from .till import open\n  with the new text of this file's imports it "
            "would not parse\n- main.py:1  from app import till\n  with the new text");
}

// Said as a name of its package it is no more than that.
TEST_F(EngineMcpMovePythonOpen, AFileThatNoImportCanTake) {
    const std::map<std::string, std::string> files{{"app/__init__.py", ""},
                                                   {"app/lamp.py", kTill},
                                                   {"app/till.py", kTill},
                                                   {"one.py", "from app import till\n"},
                                                   {"two.py", "from app import till, lamp\n"}};
    write_all(files);
    start();
    for (const std::string name : {"my-till", "class", "2till"}) {
        const auto r = move("app/till.py", "app/" + name + ".py", R"(,"apply":true)");
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        const auto why = "  `" + name + "` is no name that Python can import\n";
        EXPECT_NE(r.text.find("- one.py:1  from app import till\n" + why), std::string::npos)
            << r.text;
        EXPECT_NE(r.text.find("- two.py:1  from app import till, lamp\n" + why), std::string::npos)
            << r.text;
        expect_all(files, r.text);
    }
}

// Python finds the one that stands beside who is run, and else that of the root.
TEST_F(EngineMcpMovePythonOpen, ANameThatTwoModulesHave) {
    refuses({{"util.py", "K = 3\n"},
             {"u/util.py", "K = 9\n"},
             {"u/a.py", "import util\nV = util.K\n"},
             {"main.py", "from u.a import V\n"}},
            "util.py", "lib/tools.py",
            "- u/a.py:1  import util\n  it may be of u/util.py or of util.py, by where the program "
            "is started\n");
}

// `r` is no package by a file of its own, and Python may search the directory above it.
TEST_F(EngineMcpMovePythonOpen, ANeighbourWhosePackageIsInADirectoryThatIsNone) {
    refuses({{"r/t/__init__.py", ""},
             {"r/t/core.py", "from . import delta\nV = delta.K\n"},
             {"r/t/delta.py", "K = 3\n"},
             {"main.py", "from r.t.core import V\n"}},
            "r/t/core.py", "r/core.py",
            "- r/t/core.py:1  from . import delta\n  `r/t` is not below");
}

TEST_F(EngineMcpMovePythonOpen, ASourceDirectoryThatNobodyNames) {
    refuses({{"config.py", "K = 3\n"}, {"main.py", "import config\n"}}, "config.py",
            "src/config.py",
            "- main.py:1  import config\n  it would be found in src/ if Python searches that");
}

// `python src/main.py` looks in src/, and not in the directory it is started in.
TEST_F(EngineMcpMovePythonOpen, AModuleThatLeavesTheScriptBesideIt) {
    refuses({{"src/till.py", kTill}, {"src/main.py", "import till\n\ntill.open()\n"}},
            "src/till.py", "./till.py",
            "- src/main.py:1  import till\n  it was found beside the file it is in");
}

// Python takes a package before a module of its name, and a module before a directory that is none.
TEST_F(EngineMcpMovePythonOpen, AModuleBehindAPackageOfItsNewName) {
    refuses(
        {{"app/__init__.py", ""},
         {"app/till.py", kTill},
         {"app/desk/__init__.py", ""},
         {"by_name.py", "import app.till as t\n"},
         {"main.py", "from app import till\n"}},
        "app/till.py", "app/desk.py",
        "- by_name.py:1  import app.till as t\n  Python would find app/desk/__init__.py by that "
        "name, and not app/desk.py\n- main.py:1  from app import till\n  Python would find "
        "app/desk/__init__.py");
}

TEST_F(EngineMcpMovePythonOpen, AModuleBelowOneThatIsNoPackage) {
    refuses(
        {{"app/__init__.py", ""},
         {"app/till.py", kTill},
         {"app/core.py", ""},
         {"by_name.py", "import app.till as t\n"},
         {"main.py", "from app import till\n"}},
        "app/till.py", "app/core/till.py",
        "- by_name.py:1  import app.till as t\n  Python would find app/core.py by that name, and "
        "not app/core/till.py\n- main.py:1  from app import till\n  Python would find "
        "app/core.py");
}

TEST_F(EngineMcpMovePythonOpen, AUseWithACommentInItsName) {
    refuses({{"app/__init__.py", ""},
             {"app/till.py", kTill},
             {"main.py", "import app.till\n\nx = (app  # ours\n     .till.open())\n"}},
            "app/till.py", "app/desk.py",
            "- main.py:1  import app.till\n  `app.till` is used with a comment in its name\n");
}

TEST_F(EngineMcpMovePythonOpen, AStatementWithBlanksInItsName) {
    refuses({{"app/__init__.py", ""}, {"app/till.py", kTill}, {"main.py", "import app . till\n"}},
            "app/till.py", "app/desk.py",
            "- main.py:1  import app . till\n  it is written in a way that is not read here\n");
}

// Of the two `app`, the one that is gone with the import is used for more.
TEST_F(EngineMcpMovePythonOpen, APackageThatTheImportNoLongerBrings) {
    refuses({{"app/__init__.py", "VERSION = 1\n"},
             {"shop/__init__.py", ""},
             {"app/till.py", kTill},
             {"main.py", "import app.till\n\napp.till.open()\nprint(app.VERSION)\n"}},
            "app/till.py", "shop/till.py", "`app` is used here for more than this module");
}

} // namespace
