// Where an absolute import of Python starts: at the folder of the file, at the root of the
// workspace and at `src`, at the folder that holds the importer's own outermost package, and at
// each folder above the file, as when a project inside the workspace is run from its own.
#include "edge_cases.hpp"

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonRoots : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonRoots, AnImportStartsAboveItsOwnPackage) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kRow = "class Row:\n    def run(self):\n        return 1\n";
const std::string kGo = "from app.models import Row\n\n\ndef go():\n    Row().run()\n";

/// `importer`, with kGo in it, and the empty files `beside`; another `run` makes a guess of one.
EdgeCase asks(const char* what, const std::string& importer, const std::string& models,
              const std::vector<std::string>& beside, const std::string& expected = "certain") {
    EdgeCase out{what,
                 {{models, kRow}, {importer, kGo}, {"other/row.py", kRow}},
                 importer + ":go",
                 models + ":Row.run",
                 expected};
    for (const auto& path : beside) {
        out.files[path] = "";
    }
    return out;
}

/// An app/models.py at the root, and one in the project `backend`.
EdgeCase two_have(const char* what, const std::string& importer, const std::string& models,
                  const std::string& expected) {
    return {what,
            {{"app/__init__.py", ""},
             {"app/models.py", kRow},
             {"backend/app/__init__.py", ""},
             {"backend/app/models.py", kRow},
             {importer, kGo}},
            importer + ":go",
            models + ":Row.run",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Folders, PythonRoots,
    ::testing::Values(
        asks("a package in a folder", "backend/app/main.py", "backend/app/models.py",
             {"backend/app/__init__.py"}),
        asks("from a package in it", "backend/app/api/v1/main.py", "backend/app/models.py",
             {"backend/app/__init__.py", "backend/app/api/__init__.py",
              "backend/app/api/v1/__init__.py"}),
        asks("without an __init__", "backend/app/api/main.py", "backend/app/models.py", {}),
        asks("the package beside its own", "backend/tests/test_row.py", "backend/app/models.py",
             {"backend/app/__init__.py", "backend/tests/__init__.py"}),
        // `import app` of `shop/app/main.py` is no `shop.app`, whose name is that in full.
        asks("a package in a package", "backend/shop/app/main.py", "backend/shop/app/models.py",
             {"backend/shop/__init__.py", "backend/shop/app/__init__.py"}, "none"),
        EdgeCase{"a module of the package",
                 {{"scripts/quality/__init__.py", ""},
                  {"scripts/quality/check.py", "def run():\n    return 1\n"},
                  {"scripts/quality/tests/__init__.py", ""},
                  {"scripts/quality/tests/test_check.py",
                   "from quality import check\n\n\ndef test_run():\n    check.run()\n"}},
                 "scripts/quality/tests/test_check.py:test_run",
                 "scripts/quality/check.py:run",
                 "certain"},
        two_have("from the package itself", "backend/app/main.py", "app/models.py", "candidate"),
        two_have("its own", "backend/app/main.py", "backend/app/models.py", "candidate"),
        two_have("from the package at the root", "app/main.py", "app/models.py", "certain"),
        two_have("from a folder of it", "app/api/main.py", "app/models.py", "certain"),
        // The library's: in `far.json` it is another module that has the name.
        EdgeCase{"a library with the name of a package",
                 {{"far/__init__.py", ""},
                  {"far/json/__init__.py", "def loads(text):\n    return text\n"},
                  {"far/json/read.py", "import json\n\n\ndef go():\n    json.loads(1)\n"}},
                 "far/json/read.py:go",
                 "far/json/__init__.py:loads",
                 "none"},
        EdgeCase{"a library with the name of a file beside it",
                 {{"far/__init__.py", ""},
                  {"far/json.py", "def loads(text):\n    return text\n"},
                  {"far/read.py", "import json\n\n\ndef go():\n    json.loads(1)\n"}},
                 "far/read.py:go",
                 "far/json.py:loads",
                 "none"},
        // From the root and as a script it is the library's, started in `far` the package.
        EdgeCase{"a library with the name of the outermost package",
                 {{"far/json/__init__.py", "def loads(text):\n    return text\n"},
                  {"far/json/read.py", "import json\n\n\ndef go():\n    json.loads(1)\n"}},
                 "far/json/read.py:go",
                 "far/json/__init__.py:loads",
                 "none"},
        EdgeCase{"or of a folder that is none",
                 {{"far/json/tools.py", "def loads(text):\n    return text\n"},
                  {"far/json/v1/read.py",
                   "from json import tools\n\n\ndef go():\n    tools.loads(1)\n"}},
                 "far/json/v1/read.py:go",
                 "far/json/tools.py:loads",
                 "none"},
        // The root comes before the library, for a program that is started there.
        EdgeCase{"where the root has that package",
                 {{"json/__init__.py", "def loads(text):\n    return text\n"},
                  {"json/read.py", "import json\n\n\ndef go():\n    json.loads(1)\n"}},
                 "json/read.py:go",
                 "json/__init__.py:loads",
                 "certain"},
        // `python far/read.py` gets that file, `python -m far.read` the library's.
        EdgeCase{"where a script finds that file",
                 {{"far/json.py", "def loads(text):\n    return text\n"},
                  {"far/read.py", "import json\n\n\ndef go():\n    json.loads(1)\n"}},
                 "far/read.py:go",
                 "far/json.py:loads",
                 "candidate"}));

/// The class that `store.Row()` of app/main.py makes, which has `imports`, beside an app/store.py.
EdgeCase beside(const char* what, const std::string& imports, const std::string& expected) {
    return {what,
            {{"app/store.py", kRow}, {"app/main.py", imports + "\n\ndef go():\n    store.Row()\n"}},
            "app/main.py:go",
            "app/store.py:Row",
            expected};
}

// `import store` finds that file where main.py is run as a script. Then nothing finds `app`, so of
// a file that says `app.store` too the shorter name is a library's.
INSTANTIATE_TEST_SUITE_P(
    BesideTheFile, PythonRoots,
    ::testing::Values(
        beside("by its name alone", "import store\n", "certain"),
        beside("and by its folder", "import store\nfrom app import store as ours\n", "none"),
        beside("and what it has, by its folder", "import store\nfrom app.store import Row\n",
               "none"),
        beside("and what it has, from beside it", "import store\nfrom .store import Row\n", "none"),
        beside("and another file by the folder", "import store\nfrom app.stores import Row\n",
               "certain")));

/// `json.loads(..)` in `importer`, which has `imports` and a json.py beside it.
EdgeCase namesake(const char* what, const std::string& imports, const std::string& expected) {
    return {what,
            {{"app/json/json.py", "def loads(text):\n    return text\n"},
             {"app/json/read.py", imports + "import json\n\n\ndef go():\n    json.loads(1)\n"}},
            "app/json/read.py:go",
            "app/json/json.py:loads",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    BesideAFileOfTheFoldersName, PythonRoots,
    ::testing::Values(
        namesake("by its name alone", "", "candidate"),
        namesake("beside another file of it", "from .tools import run\n", "none"),
        namesake("and by its folder", "from app.json.json import loads as ours\n", "none"),
        namesake("from beside it", "from .json import loads as ours\n", "none"),
        namesake("from above it", "from ..json.json import loads as ours\n", "none")));

/// What `go` of `importer`, in which `text` stands, calls beside `files`, of which each that is no
/// `__init__.py`, and the one of `to`, has a class `Row` and a function `get`.
EdgeCase library(const char* what, const std::string& importer, const std::string& text,
                 const std::vector<std::string>& files, const std::string& to,
                 const std::string& expected) {
    EdgeCase out{what, {{importer, text}}, importer + ":go", to, expected};
    for (const auto& path : files) {
        const bool empty = path.ends_with("__init__.py") && !to.starts_with(path);
        out.files[path] = empty ? "" : kRow + "\n\ndef get():\n    return 1\n";
    }
    return out;
}

const std::string kGet = "\n\ndef go():\n    aiohttp.get()\n";
const std::vector<std::string> kInPackage{"shop/__init__.py", "shop/util/__init__.py",
                                          "shop/util/aiohttp.py", "shop/const.py"};

/// `aiohttp.get()` in shop/util/where.py, which has `imports`, beside a file that is called so.
EdgeCase called_like(const char* what, const std::string& imports, const std::string& expected,
                     const std::string& text = kGet) {
    return library(what, "shop/util/where.py", imports + text, kInPackage,
                   "shop/util/aiohttp.py:get", expected);
}

// In Python 3 no absolute import means a file beside it, but where that folder is a root of
// sys.path. Of a file that speaks of its package it is none.
INSTANTIATE_TEST_SUITE_P(
    CalledLikeALibrary, PythonRoots,
    ::testing::Values(
        called_like("in a file that speaks of its package", "import aiohttp\nimport shop.const\n",
                    "none"),
        called_like("or takes something of it", "import aiohttp\nfrom shop.const import Row\n",
                    "none"),
        called_like("or of the folder", "import aiohttp\nfrom ..const import Row\n", "none"),
        called_like("and what it has", "from aiohttp import get\nfrom ..const import Row\n", "none",
                    "\n\ndef go():\n    get()\n"),
        called_like("all that it has", "from aiohttp import *\nfrom ..const import Row\n", "none",
                    "\n\ndef go():\n    get()\n"),
        called_like("under another name", "import aiohttp as web\nfrom ..const import Row\n",
                    "none", "\n\ndef go():\n    web.get()\n"),
        // `python shop/util/where.py` finds the file, `python -m shop.util.where` a library.
        called_like("where nothing tells", "import aiohttp\n", "candidate"),
        called_like("where nothing tells of what it has", "from aiohttp import get\n", "candidate",
                    "\n\ndef go():\n    get()\n"),
        called_like("nor of all that it has", "from aiohttp import *\n", "candidate",
                    "\n\ndef go():\n    get()\n"),
        library("nor of a class of it", "shop/util/where.py",
                "import aiohttp\n\n\ndef go():\n    aiohttp.Row()\n", kInPackage,
                "shop/util/aiohttp.py:Row", "candidate"),
        library("nor of what an object of it has", "shop/util/where.py",
                "import aiohttp\n\n\ndef go():\n    aiohttp.Row().run()\n", kInPackage,
                "shop/util/aiohttp.py:Row.run", "candidate"),
        library("a package", "shop/where.py", "import aiohttp\nfrom .const import Row\n" + kGet,
                {"shop/__init__.py", "shop/const.py", "shop/aiohttp/__init__.py"},
                "shop/aiohttp/__init__.py:get", "none"),
        library("a folder of the package", "shop/where.py",
                "from aiohttp.web import get\nfrom .const import Row\n\n\ndef go():\n    get()\n",
                {"shop/__init__.py", "shop/const.py", "shop/aiohttp/web.py"},
                "shop/aiohttp/web.py:get", "none"),
        library("an __init__, which no script is", "shop/__init__.py",
                "from aiohttp import get\n\n\ndef go():\n    get()\n", {"shop/aiohttp.py"},
                "shop/aiohttp.py:get", "none"),
        // Whoever imports shop.aiohttp puts that in the place of the library's.
        library("and whose name for a module its own file takes", "shop/__init__.py",
                "import aiohttp\n" + kGet, {"shop/aiohttp.py"}, "shop/aiohttp.py:get", "candidate"),
        // Python has it by that name, once another file has imported it. It may mean the library:
        // what else would it import that for?
        library("that very file", "shop/aiohttp.py",
                "import aiohttp\n\n\ndef get():\n    return 1\n" + kGet, {}, "shop/aiohttp.py:get",
                "candidate"),
        library("that very file at the root", "aiohttp.py",
                "import aiohttp\n\n\ndef get():\n    return 1\n" + kGet, {}, "aiohttp.py:get",
                "candidate"),
        library("what that very file has above it", "aiohttp.py",
                "def get():\n    return 1\n\n\nfrom aiohttp import get as far\n\n\ndef go():\n"
                "    far()\n",
                {}, "aiohttp.py:get", "candidate"),
        library("what that very file has when it runs", "aiohttp.py",
                "def go():\n    from aiohttp import get as far\n    far()\n\n\ndef get():\n"
                "    return 1\n",
                {}, "aiohttp.py:get", "candidate"),
        // It has no `get` yet: such an import of itself fails.
        library("nor what stands below in it", "aiohttp.py",
                "from aiohttp import get as far\n\n\ndef get():\n    return 1\n\n\ndef go():\n"
                "    far()\n",
                {}, "aiohttp.py:get", "none"),
        library("that very file, in a package", "shop/aiohttp.py",
                "import aiohttp\n\n\ndef get():\n    return 1\n" + kGet, {"shop/__init__.py"},
                "shop/aiohttp.py:get", "none"),
        library("nor what is built in", "time.py",
                "import time\n\n\ndef get():\n    return 1\n\n\ndef go():\n    time.get()\n", {},
                "time.py:get", "none"),
        library("beside a script", "jobs/where.py", "import aiohttp\n" + kGet, {"jobs/aiohttp.py"},
                "jobs/aiohttp.py:get", "certain"),
        library("beside a file that no script can be", "jobs/where.py",
                "import aiohttp\nfrom .const import Row\n" + kGet,
                {"jobs/aiohttp.py", "jobs/const.py"}, "jobs/aiohttp.py:get", "candidate"),
        // Python has these before it looks for any file.
        library("one that is built in", "jobs/where.py",
                "import time\n\n\ndef go():\n    time.get()\n", {"jobs/time.py"},
                "jobs/time.py:get", "none"),
        library("one that it starts with, at the root", "where.py",
                "import os\n\n\ndef go():\n    os.get()\n", {"os.py"}, "os.py:get", "none")));

/// `tool.get()` in shop/main.py, which has `imports`, with a tool.py in the package and at the
/// root.
EdgeCase two_tools(const char* what, const std::string& imports, const std::string& to,
                   const std::string& expected) {
    return library(what, "shop/main.py", imports + "\n\ndef go():\n    tool.get()\n",
                   {"tool.py", "shop/tool.py", "shop/const.py", "shop/__init__.py"}, to + ":get",
                   expected);
}

// `python shop/main.py` takes the one of the package, `python -m shop.main` the root's.
INSTANTIATE_TEST_SUITE_P(
    ThePackageAndTheRootHaveIt, PythonRoots,
    ::testing::Values(two_tools("the package's", "import tool\n", "shop/tool.py", "candidate"),
                      two_tools("the root's", "import tool\n", "tool.py", "candidate"),
                      two_tools("no script speaks of its package",
                                "import tool\nfrom . import const\n", "tool.py", "certain"),
                      two_tools("and has not the one beside it",
                                "import tool\nfrom . import const\n", "shop/tool.py", "none")));

const std::string kFrom = "from shop import get\n\n\ndef go():\n    get()\n";

/// `get()` of src/tests/test_go.py, beside a shop.py, with a package `shop` in src.
EdgeCase two_shops(const char* what, const std::string& to, const std::string& expected,
                   const std::string& beside = "def get():\n    return 1\n",
                   const std::string& root = "def get():\n    return 2\n") {
    return {what,
            {{"src/shop/__init__.py", root},
             {"src/tests/shop.py", beside},
             {"src/tests/test_go.py", kFrom}},
            "src/tests/test_go.py:go",
            to + ":get",
            expected};
}

// `python src/tests/test_go.py` and pytest take the one beside it, `python -m tests.test_go` in src
// the package. Where the first on the path has no `get`, Python ends with an ImportError: the call
// that is ever made is one of the other's.
INSTANTIATE_TEST_SUITE_P(
    TwoRootsHaveIt, PythonRoots,
    ::testing::Values(two_shops("the one beside it", "src/tests/shop.py", "candidate"),
                      two_shops("the one of the root", "src/shop/__init__.py", "candidate"),
                      two_shops("the only one that has the name", "src/shop/__init__.py", "certain",
                                "LIMIT = 3\n"),
                      two_shops("the only one beside it that has it", "src/tests/shop.py",
                                "certain", "def get():\n    return 1\n", "LIMIT = 3\n"),
                      EdgeCase{"but where the file has another for that error",
                               {{"src/shop/__init__.py", "def get():\n    return 2\n"},
                                {"src/tests/shop.py", "LIMIT = 3\n"},
                                {"src/tests/test_go.py",
                                 "try:\n    from shop import get\nexcept ImportError:\n"
                                 "    def get():\n        return 3\n\n\ndef go():\n    get()\n"}},
                               "src/tests/test_go.py:go",
                               "src/shop/__init__.py:get",
                               "candidate"}));

/// `get()` of `importer`, with a shop.py at the root, where `root` stands, and one in src.
EdgeCase root_and_src(const char* what, const std::string& importer, const std::string& to,
                      const std::string& expected,
                      const std::string& root = "def get():\n    return 1\n") {
    return {what,
            {{"shop.py", root}, {"src/shop.py", "def get():\n    return 2\n"}, {importer, kFrom}},
            importer + ":go",
            to + ":get",
            expected};
}

// `python -m app.use` in src takes the one there. Started at the root, with src on the path as
// well, it is the root's.
INSTANTIATE_TEST_SUITE_P(
    RootAndSrcHaveIt, PythonRoots,
    ::testing::Values(
        root_and_src("the root's, from src", "src/app/use.py", "shop.py", "candidate"),
        root_and_src("the one of src, from there", "src/app/use.py", "src/shop.py", "candidate"),
        root_and_src("from beside both", "tests/test_go.py", "shop.py", "candidate"),
        root_and_src("from the root, which comes first then", "use.py", "shop.py", "certain"),
        root_and_src("the only one that has the name", "src/app/use.py", "src/shop.py", "certain",
                     "LIMIT = 3\n"),
        EdgeCase{
            "the package that the file is of",
            {{"shop/till.py", kRow},
             {"src/shop/till.py", kRow},
             {"shop/desk/use.py", "from shop.till import Row\n\n\ndef go():\n    Row().run()\n"}},
            "shop/desk/use.py:go",
            "shop/till.py:Row.run",
            "certain"}));

/// `get()` that main.py takes from shop/till.py, with these files besides, each with a `get` too.
EdgeCase below_shop(const char* what, const std::vector<std::string>& besides,
                    const std::string& expected) {
    const std::string get = "def get():\n    return 1\n";
    EdgeCase out{what,
                 {{"shop/till.py", get},
                  {"main.py", "from shop.till import get\n\n\ndef go():\n    get()\n"}},
                 "main.py:go",
                 "shop/till.py:get",
                 expected};
    for (const auto& path : besides) {
        out.files[path] = get;
    }
    return out;
}

// Python takes shop.py before a folder that says of itself no package, and `shop.till` is an error.
INSTANTIATE_TEST_SUITE_P(
    AFileAndAFolderOfOneName, PythonRoots,
    ::testing::Values(
        below_shop("the folder alone", {}, "certain"),
        below_shop("the file comes first", {"shop.py"}, "none"),
        below_shop("but not before a package", {"shop.py", "shop/__init__.py"}, "certain"),
        // With src on the path its package is the one.
        below_shop("a package of src may come before the folder",
                   {"src/shop/__init__.py", "src/shop/till.py"}, "candidate"),
        below_shop("a folder of src does not", {"src/shop/till.py"}, "certain"),
        below_shop("nor does one before the root's package",
                   {"shop/__init__.py", "src/shop/__init__.py", "src/shop/till.py"}, "certain")));

/// `get()` that `importer` takes from src/shop/till.py, where `beside` stands too.
EdgeCase below_src(const char* what, const std::string& importer, const std::string& beside,
                   const std::string& expected) {
    return {what,
            {{"src/shop/till.py", "def get():\n    return 1\n"},
             {beside, "LIMIT = 3\n"},
             {importer, "from shop.till import get\n\n\ndef go():\n    get()\n"}},
            importer + ":go",
            "src/shop/till.py:get",
            expected};
}

// The root comes first for a file in it, and there `shop` has no `till`: only a program that puts
// `src` before the root gets to the one in it.
INSTANTIATE_TEST_SUITE_P(
    TheRootHasAnotherOfTheName, PythonRoots,
    ::testing::Values(below_src("a file", "main.py", "shop.py", "candidate"),
                      below_src("a package", "main.py", "shop/__init__.py", "candidate"),
                      below_src("a folder is none", "main.py", "shop/lamp.py", "certain"),
                      below_src("in the package itself", "shop/use.py", "shop/__init__.py",
                                "candidate"),
                      below_src("from src", "src/app/use.py", "shop.py", "certain")));

/// Two projects of one workspace, each with a package `app`, asked from `from` about the one of
/// `of`.
EdgeCase twins(const char* what, const std::string& from, const std::string& of,
               const std::string& expected) {
    return {what,
            {{"examples/a/app/__init__.py", ""},
             {"examples/a/app/models.py", kRow},
             {"examples/b/app/__init__.py", ""},
             {"examples/b/app/models.py", kRow},
             {from, kGo}},
            from + ":go",
            "examples/" + of + "/app/models.py:Row.run",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    ProjectInAProject, PythonRoots,
    ::testing::Values(
        asks("from its tests", "backend/tests/test_row.py", "backend/app/models.py",
             {"backend/app/__init__.py"}),
        asks("from a folder of its tests", "examples/shop/tests/unit/db/test_row.py",
             "examples/shop/app/models.py", {"examples/shop/app/__init__.py"}),
        asks("a package without an __init__", "backend/tests/test_row.py", "backend/app/models.py",
             {}),
        twins("one of two, from its own tests", "examples/a/tests/test_row.py", "a", "certain"),
        twins("the other, from its own", "examples/b/tests/test_row.py", "b", "certain"),
        twins("not the other's", "examples/a/tests/test_row.py", "b", "none"),
        twins("neither, from above both", "examples/run.py", "a", "none"),
        twins("neither, from beside both", "examples/c/run.py", "b", "none"),
        // The first `app` that Python finds is the one, though it has no `models`.
        asks("the root has another", "backend/tests/test_row.py", "backend/app/models.py",
             {"backend/app/__init__.py", "app/__init__.py"}, "none"),
        asks("`src` has another", "backend/tests/test_row.py", "backend/app/models.py",
             {"backend/app/__init__.py", "src/app.py"}, "none"),
        asks("the file has another beside it", "backend/tests/test_row.py", "backend/app/models.py",
             {"backend/app/__init__.py", "backend/tests/app.py"}, "none"),
        asks("a nearer folder has another", "backend/jobs/tests/test_row.py",
             "backend/app/models.py", {"backend/app/__init__.py", "backend/jobs/app/__init__.py"},
             "none"),
        // What is in a package is `jobs.app`: Python goes by it.
        asks("a nearer package has a part of that name", "backend/jobs/tests/test_row.py",
             "backend/app/models.py",
             {"backend/app/__init__.py", "backend/jobs/__init__.py",
              "backend/jobs/app/__init__.py"}),
        asks("the folder above is a package", "backend/tests/test_row.py", "backend/app/models.py",
             {"backend/__init__.py", "backend/app/__init__.py"}, "none"),
        // Which of the two it is the folder says that the tests are started in.
        two_have("the root's, from the tests of the project", "backend/tests/test_row.py",
                 "app/models.py", "candidate"),
        two_have("the project's, from its tests", "backend/tests/test_row.py",
                 "backend/app/models.py", "candidate"),
        two_have("the root's, from its tests", "tests/test_row.py", "app/models.py", "certain"),
        EdgeCase{"the one in `src`, from the tests of the project",
                 {{"src/app/models.py", kRow},
                  {"backend/app/models.py", kRow},
                  {"backend/tests/test_row.py", kGo}},
                 "backend/tests/test_row.py:go",
                 "src/app/models.py:Row.run",
                 "candidate"},
        // `python tools/jobs/send.py` gets the library's: no path has `tools`.
        EdgeCase{"a folder with the name of a library",
                 {{"tools/email/__init__.py", "def message():\n    return 1\n"},
                  {"tools/jobs/send.py", "import email\n\n\ndef go():\n    email.message()\n"}},
                 "tools/jobs/send.py:go",
                 "tools/email/__init__.py:message",
                 "none"}));

} // namespace
