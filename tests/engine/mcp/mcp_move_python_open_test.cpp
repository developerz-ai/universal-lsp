// `rename` of a Python module where an import may be of something else, before the move or after
// it: nothing is written until somebody has looked.
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace {

constexpr auto kApply = R"(,"apply":true)";
constexpr auto kTill = "def open():\n    return 1\n";

class EngineMcpMovePythonDoubt : public ulsp::test::FileMoves {
protected:
    void refuses(const std::map<std::string, std::string>& files, const std::string& from,
                 const std::string& to, const std::string& told) {
        write_only(files);
        start();
        const auto r = move(from, to, kApply);
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find(told), std::string::npos) << told << "\n" << r.text;
        expect_all(files, r.text);
    }

    void applies(const std::map<std::string, std::string>& files, const std::string& from,
                 const std::string& to, const std::map<std::string, std::string>& after) {
        write_only(files);
        start();
        const auto r = move(from, to, kApply);
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
        expect_all(after, r.text);
    }
};

// `python tools/run.py` finds it, and `python -m tools.run` the library's.
TEST_F(EngineMcpMovePythonDoubt, AModuleThatPythonHasToo) {
    refuses({{"tools/json.py", kTill}, {"tools/run.py", "import json\n\njson.open()\n"}},
            "tools/json.py", "tools/kit.py",
            "- tools/run.py:1  import json\n  it may be of tools/json.py or of Python's own "
            "`json`, by where the program is started\n");
}

// The directory is a package, so it is searched only for a file of it that is run by its path.
TEST_F(EngineMcpMovePythonDoubt, AModuleBesideAScriptInAPackage) {
    refuses({{"shop/__init__.py", ""},
             {"shop/tool.py", kTill},
             {"shop/main.py", "from tool import open\n\nopen()\n"}},
            "shop/tool.py", "shop/kit.py",
            "- shop/main.py:1  from tool import open\n  it may be of shop/tool.py or of a `tool` "
            "that is not here, by where the program is started\n");
}

// The sign of the kelvin is a `K` to Python, which looks for a K.py. An `e` and an accent behind it
// are one letter, and so is the `k` of a wide font.
TEST_F(EngineMcpMovePythonDoubt, ALetterThatPythonReadsAsAnother) {
    const std::map<std::string, std::string> files{
        {"app/__init__.py", ""}, {"app/till.py", kTill}, {"main.py", "import app.till as t\n"}};
    write_only(files);
    start();
    for (const std::string name : {"\xE2\x84\xAA", "e\xCC\x81t", "\xEF\xBD\x8Bit"}) {
        const auto r = move("app/till.py", "app/" + name + ".py", kApply);
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find("- main.py:1  import app.till as t\n  `app/" + name +
                              "` may be another name to Python, which reads one in its normal form "
                              "(NFKC)\n"),
                  std::string::npos)
            << r.text;
        expect_all(files, r.text);
    }
}

TEST_F(EngineMcpMovePythonDoubt, NotALetterThatStaysWhatItIs) {
    const std::vector<std::string> names{"\xC3\xA9t\xC3\xA9", "\xE5\xBA\x97", "\xD0\xB4"};
    std::map<std::string, std::string> files{{"app/__init__.py", ""}};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto part = "part" + std::to_string(i);
        files["app/" + part + ".py"] = kTill;
        files["use" + std::to_string(i) + ".py"] = "import app." + part + " as t\n";
    }
    write_only(files);
    start();
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto r =
            move("app/part" + std::to_string(i) + ".py", "app/" + names[i] + ".py", kApply);
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
        expect_all({{"use" + std::to_string(i) + ".py", "import app." + names[i] + " as t\n"}},
                   r.text);
    }
}

// Python asks the package for the name before it looks for a file.
TEST_F(EngineMcpMovePythonDoubt, ANameThatThePackageHasAlready) {
    refuses({{"app/__init__.py", "desk = 42\n"},
             {"app/till.py", kTill},
             {"main.py", "from app import till\n\ntill.open()\n"}},
            "app/till.py", "app/desk.py",
            "- main.py:1  from app import till\n  app/__init__.py has a `desk` of its own, which "
            "an import would take before the module\n");
}

TEST_F(EngineMcpMovePythonDoubt, ANameThatThePackageItMovesToHasAlready) {
    refuses({{"app/__init__.py", ""},
             {"app/core/__init__.py", "def till():\n    return 2\n"},
             {"app/till.py", kTill},
             {"app/a.py", "from . import till\n"}},
            "app/till.py", "app/core/till.py",
            "- app/a.py:1  from . import till\n  app/core/__init__.py has a `till` of its own");
}

// `till` is a function of the module there, and no module.
TEST_F(EngineMcpMovePythonDoubt, ANameThatThePackageTakesOutOfTheModule) {
    refuses({{"app/__init__.py", "from .core.till import till\n"},
             {"app/core/__init__.py", ""},
             {"app/core/till.py", "def till():\n    return 1\n"},
             {"main.py", "from app.core import till\n\ntill.till()\n"}},
            "app/core/till.py", "app/till.py",
            "- main.py:1  from app.core import till\n  app/__init__.py has a `till` of its own");
}

// What binds the name there is an import of the very module, by any name that it has now.
TEST_F(EngineMcpMovePythonDoubt, NotANameThatThePackageHasForTheModuleItself) {
    moves_there_and_back({.test = "",
                          .from = "app/till.py",
                          .to = "app/core/till.py",
                          .files = {{"app/__init__.py", ""},
                                    {"app/core/__init__.py", "from .. import till\n"},
                                    {"app/till.py", kTill},
                                    {"main.py", "from app import till\n\ntill.open()\n"}},
                          .after = {{"app/core/__init__.py", "from . import till\n"},
                                    {"main.py", "from app.core import till\n\ntill.open()\n"}}});
}

TEST_F(EngineMcpMovePythonDoubt, NotANameThatThePackageGivesTheModule) {
    applies({{"app/__init__.py", "from .core import till as desk\nimport app.core.till as bell\n"},
             {"app/core/__init__.py", ""},
             {"app/core/till.py", kTill},
             {"main.py", "from app.core import till\n\ntill.open()\n"}},
            "app/core/till.py", "app/desk.py",
            {{"app/__init__.py", "from . import desk\nimport app.desk as bell\n"},
             {"main.py", "from app import desk as till\n\ntill.open()\n"}});
}

// `desk.till` would be read of the parameter, and the import would take the place of the variable.
TEST_F(EngineMcpMovePythonDoubt, APackageWhoseNewNameIsTaken) {
    const std::string why = "  `desk` means something else where `app.till` is used\n";
    refuses({{"app/__init__.py", ""},
             {"app/till.py", kTill},
             {"desk/__init__.py", ""},
             {"a.py", "import app.till\n\n\ndef run(desk):\n    app.till.open()\n"
                      "    return desk\n"},
             {"b.py", "import app.till\n\ndesk = app.till.open()\n"}},
            "app/till.py", "desk/till.py",
            "- a.py:1  import app.till\n" + why + "- b.py:1  import app.till\n" + why);
}

TEST_F(EngineMcpMovePythonDoubt, NotAPackageWhoseNewNameIsTakenElsewhere) {
    applies({{"app/__init__.py", ""},
             {"app/till.py", kTill},
             {"desk/__init__.py", ""},
             {"desk/lamp.py", kTill},
             {"main.py", "import app.till\nimport desk.lamp\n\napp.till.open()\ndesk.lamp.open()\n"
                         "\n\ndef run(desk):\n    return desk\n"}},
            "app/till.py", "desk/till.py",
            {{"main.py", "import desk.till\nimport desk.lamp\n\ndesk.till.open()\n"
                         "desk.lamp.open()\n\n\ndef run(desk):\n    return desk\n"}});
}

// Without its `__init__.py` app/core/ is no package, and Python takes core.py before it.
TEST_F(EngineMcpMovePythonDoubt, AModuleThatThePackageHidUntilItWent) {
    refuses({{"app/__init__.py", ""},
             {"app/core.py", "K = 1\n"},
             {"app/core/__init__.py", "from .till import open\n"},
             {"app/core/till.py", kTill}},
            "app/core/__init__.py", "app/elsewhere.py",
            "- app/core/__init__.py:1  from .till import open\n  Python would find app/core.py by "
            "that name, and not app/core/till.py\n");
}

// `python -m src.app.run` finds no `other`, and nothing says that src/ is searched.
TEST_F(EngineMcpMovePythonDoubt, ANeighbourThatLeavesThePackageBelowSrc) {
    refuses({{"src/app/__init__.py", ""},
             {"src/app/run.py", "from . import till\n"},
             {"src/app/till.py", kTill},
             {"src/other/__init__.py", ""}},
            "src/app/till.py", "src/other/till.py",
            "- src/app/run.py:1  from . import till\n  `src/other` is not below a directory that "
            "this file is known to import from\n");
}

TEST_F(EngineMcpMovePythonDoubt, ANeighbourBelowSrcThatOnlyACommentNames) {
    refuses({{"pyproject.toml", "# src\n[project]\nname = \"app\"\n"},
             {"src/app/__init__.py", ""},
             {"src/app/run.py", "from . import till\n"},
             {"src/app/till.py", kTill},
             {"src/other/__init__.py", ""}},
            "src/app/till.py", "src/other/till.py",
            "- src/app/run.py:1  from . import till\n  `src/other` is not below a directory that "
            "this file is known to import from\n");
}

TEST_F(EngineMcpMovePythonDoubt, NotWhereTheProjectSaysThatSrcIsSearched) {
    applies({{"pyproject.toml", "[tool.setuptools.packages.find]\nwhere = [\"src\"]\n"},
             {"src/app/__init__.py", ""},
             {"src/app/run.py", "from . import till\n"},
             {"src/app/till.py", kTill},
             {"src/other/__init__.py", ""}},
            "src/app/till.py", "src/other/till.py",
            {{"src/app/run.py", "from other import till\n"}});
}

// The `app` of one function is none of another's.
TEST_F(EngineMcpMovePythonDoubt, APackageThatOnlyAnotherFunctionImports) {
    refuses({{"app/__init__.py", ""},
             {"app/other.py", kTill},
             {"app/tool.py", kTill},
             {"desk/__init__.py", ""},
             {"main.py", "def a():\n    import app.tool\n\n    app.tool.open()\n    print(app)\n"
                         "\n\ndef b():\n    import app.other\n\n    app.other.open()\n"}},
            "app/tool.py", "desk/tool.py",
            "- main.py:2  import app.tool\n  `app` is used here for more than this module\n");
}

TEST_F(EngineMcpMovePythonDoubt, APackageThatTheWholeFileImports) {
    applies({{"app/__init__.py", ""},
             {"app/other.py", kTill},
             {"app/tool.py", kTill},
             {"desk/__init__.py", ""},
             {"main.py", "import app.other\n\n\ndef a():\n    import app.tool\n\n"
                         "    app.tool.open()\n    print(app)\n"}},
            "app/tool.py", "desk/tool.py",
            {{"main.py", "import app.other\n\n\ndef a():\n    import desk.tool\n\n"
                         "    desk.tool.open()\n    print(app)\n"}});
}

// The other import goes with it, and gives the file no `app` either.
TEST_F(EngineMcpMovePythonDoubt, APackageThatMovesWithAllThatIsImportedOfIt) {
    refuses({{"app/__init__.py", "VERSION = 1\n"},
             {"app/lamp.py", kTill},
             {"app/till.py", kTill},
             {"main.py", "import app.lamp\nimport app.till\n\nprint(app.VERSION)\n"}},
            "app", "desk",
            "- main.py:1  import app.lamp\n  `app` is used here for more than this module\n");
}

// `import desk as app` still does.
TEST_F(EngineMcpMovePythonDoubt, APackageThatIsImportedByItselfToo) {
    applies({{"app/__init__.py", "VERSION = 1\n"},
             {"app/till.py", kTill},
             {"main.py", "import app\nimport app.till\n\napp.till.open()\nprint(app.VERSION)\n"}},
            "app", "desk",
            {{"main.py", "import desk as app\nimport desk.till\n\ndesk.till.open()\n"
                         "print(app.VERSION)\n"}});
}

// Each of many imports of one file, and all that is said by each.
TEST_F(EngineMcpMovePythonDoubt, ManyModulesThatOneFileUses) {
    std::map<std::string, std::string> files{{"app/__init__.py", ""}};
    std::string before;
    std::string after;
    for (int i = 0; i < 40; ++i) {
        const auto name = "part" + std::to_string(i);
        files["app/" + name + ".py"] = kTill;
        before += "import app." + name + "\napp." + name + ".open()\n";
        after += "import desk." + name + "\ndesk." + name + ".open()\n";
    }
    files["main.py"] = before;
    applies(files, "app", "desk", {{"main.py", after}});
}

} // namespace
