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
        EdgeCase{"the root's own comes first",
                 {{"app/__init__.py", ""},
                  {"app/models.py", kRow},
                  {"backend/app/__init__.py", ""},
                  {"backend/app/models.py", kRow},
                  {"backend/app/main.py", kGo}},
                 "backend/app/main.py:go",
                 "app/models.py:Row.run",
                 "certain"},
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
        EdgeCase{"where a script finds that file",
                 {{"far/json.py", "def loads(text):\n    return text\n"},
                  {"far/read.py", "import json\n\n\ndef go():\n    json.loads(1)\n"}},
                 "far/read.py:go",
                 "far/json.py:loads",
                 "certain"}));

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
        namesake("by its name alone", "", "certain"),
        namesake("and by its folder", "from app.json.json import loads as ours\n", "none"),
        namesake("from beside it", "from .json import loads as ours\n", "none"),
        namesake("from above it", "from ..json.json import loads as ours\n", "none")));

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
        EdgeCase{"the root's own comes first",
                 {{"app/models.py", kRow},
                  {"backend/app/__init__.py", ""},
                  {"backend/app/models.py", kRow},
                  {"backend/tests/test_row.py", kGo}},
                 "backend/tests/test_row.py:go",
                 "app/models.py:Row.run",
                 "certain"},
        // `python tools/jobs/send.py` gets the library's: no path has `tools`.
        EdgeCase{"a folder with the name of a library",
                 {{"tools/email/__init__.py", "def message():\n    return 1\n"},
                  {"tools/jobs/send.py", "import email\n\n\ndef go():\n    email.message()\n"}},
                 "tools/jobs/send.py:go",
                 "tools/email/__init__.py:message",
                 "none"}));

} // namespace
