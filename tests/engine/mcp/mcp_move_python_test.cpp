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
    {.test = "OneNameOfSeveralGetsALineOfItsOwn",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", "VERSION = 1\n"},
               {"app/core/__init__.py", ""},
               {"app/lamp.py", kTill},
               {"app/till.py", kTill},
               {"a.py", "from app import till, lamp\n"},
               {"b.py", "from app import (\n    lamp,\n    till,  # the desk\n)\n"},
               {"c.py", "def run():\n    from app import VERSION, till  # late\n    till.open()\n"},
               {"d.py", "from app import lamp, till; lamp.open()\n"}},
     .after = {{"a.py", "from app import lamp\nfrom app.core import till\n"},
               {"b.py", "from app import (\n    lamp,\n)\nfrom app.core import till  # the desk\n"},
               {"c.py", "def run():\n    from app import VERSION  # late\n"
                        "    from app.core import till\n    till.open()\n"},
               {"d.py", "from app import lamp; from app.core import till; lamp.open()\n"}},
     .back = false},
    // What is removed of two names may meet, and a comment between them is neither's.
    {.test = "SeveralNamesOfABracket",
     .from = "app/till.py",
     .to = "app/core/till.py",
     .files = {{"app/__init__.py", ""},
               {"app/core/__init__.py", ""},
               {"app/lamp.py", kTill},
               {"app/till.py", kTill},
               {"a.py", "from app import (lamp,\n    till,\n    till as bell)\n"},
               {"b.py", "from app import (till,\n    till as bell,\n    lamp)\n"},
               {"c.py", "from app import (lamp, till,  # both\n    till as bell)\n"},
               {"d.py", "from app import (lamp\n    , till\n    , till as bell)\n"},
               {"e.py", "from app import lamp, \\\n    till\n"}},
     .after = {{"a.py", "from app import (lamp,\n)\nfrom app.core import till\n"
                        "from app.core import till as bell\n"},
               {"b.py", "from app import (\n    lamp)\nfrom app.core import till\n"
                        "from app.core import till as bell\n"},
               {"c.py", "from app import (lamp,  # both\n    )\nfrom app.core import till\n"
                        "from app.core import till as bell\n"},
               {"d.py", "from app import (lamp\n    \n    )\nfrom app.core import till\n"
                        "from app.core import till as bell\n"},
               {"e.py", "from app import lamp\nfrom app.core import till\n"}},
     .back = false},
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
     .after = {{"app/__init__.py", "from app import lamp\nfrom app import desk as till\n"},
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

// Of the two `app`, the one that is gone with the import is used for more.
TEST_F(EngineMcpMovePythonOpen, APackageThatTheImportNoLongerBrings) {
    refuses({{"app/__init__.py", "VERSION = 1\n"},
             {"shop/__init__.py", ""},
             {"app/till.py", kTill},
             {"main.py", "import app.till\n\napp.till.open()\nprint(app.VERSION)\n"}},
            "app/till.py", "shop/till.py", "`app` is used here for more than this module");
}

} // namespace
