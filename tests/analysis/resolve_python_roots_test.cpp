// Where an absolute import of Python starts: at the folder of the file, at the root of the
// workspace and at `src`, and at the folder that holds the importer's own outermost package.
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
        // `backend` is on no path that the files tell of: whoever runs the test says it.
        asks("one beside a folder that is no package", "backend/tests/test_row.py",
             "backend/app/models.py", {"backend/app/__init__.py"}, "none"),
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
                 "none"}));

} // namespace
