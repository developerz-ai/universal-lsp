// What a Python package has by a name hangs on the order of its statements, and who takes the name
// from it, or all it has, asks again when a save changes that: each statement put above and below
// each other one, against a fresh graph.
#include "one_save.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;

const std::string kRun = "def run():\n    return 1\n\n\n";

const std::vector<std::pair<std::string, std::string>> kStatements{
    {"nothing", "LIMIT = 3\n"},
    {"a definition", kRun},
    {"one that may not run", "if LIMIT:\n    def run():\n        return 1\n"},
    {"an import", "from .impl import run\n"},
    {"an import of a library", "from lib import run\n"},
    {"one that may fail", "try:\n    from lib import run\nexcept ImportError:\n    pass\n"},
    {"a module", "import pkg.impl as run\n"},
    {"a star", "from .whole import *\n"},
    {"a star that may not run", "if LIMIT:\n    from .whole import *\n"},
    {"a star without the name", "from .bare import *\n"},
    {"a library's star", "from lib import *\n"},
    {"a list of names", "__all__ = [\"run\"]\n"},
    {"a list without it", "__all__ = [\"LIMIT\"]\n"},
    {"a function's import, for all", "def put():\n    global run\n    from .impl import run\n"},
    {"one of several values", "run, LIMIT = both()\n"},
    {"a value", "run = other()\n"},
    {"a function's value, for all", "def set():\n    global run\n    run = other()\n"},
    {"a type and no value", "run: object\n"},
    {"one that takes it back", "from .back import *\n"},
};

const std::string kBase = "class Base:\n    side = 1\n";

class PythonSaves : public testing::TestWithParam<std::size_t> {};

TEST_P(PythonSaves, LeaveWhatAFreshGraphSays) {
    const auto& [above, first] = kStatements[GetParam()];
    for (const auto start : {test::Start::extracted, test::Start::restored}) {
        test::Project files{
            {"pkg/__init__.py", first},
            {"pkg/impl.py", kRun},
            {"pkg/whole.py", kRun},
            {"pkg/bare.py", "LIMIT = 3\n"},
            {"pkg/run.py", "def open():\n    return 1\n"},
            {"pkg/back.py", "from . import run\n\n\ndef go():\n    run()\n"},
            {"use.py", "from pkg import run\n\n\ndef go():\n    run()\n    run.open()\n"},
            {"over.py", kRun + "from pkg import *\n\n\ndef go():\n    run()\n"},
            {"far.py", "from over import run\n\n\ndef go():\n    run()\n"}};
        test::ExtractedFiles extracted;
        auto graph = std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
        test::load(*graph, files, extracted);
        std::set<std::string> unlabelled;
        if (start == test::Start::restored) {
            graph = test::restored(*graph, files, extracted);
            for (const auto& [path, _] : files) {
                unlabelled.insert(path);
            }
        }
        const auto save = [&](const std::string& text) {
            files["pkg/__init__.py"] = text;
            test::feed(*graph, "pkg/__init__.py", text, extracted);
            for (const auto file : graph->settle()) {
                unlabelled.erase(std::string(graph->resolver().path(file)));
            }
            return test::differs(*graph, files, unlabelled, extracted);
        };
        for (const auto& [below, second] : kStatements) {
            EXPECT_EQ(save(first + second), "") << above << ", and now below it " << below;
            EXPECT_EQ(save(second + first), "") << below << " is now above " << above;
            EXPECT_EQ(save(second), "") << above << " is gone from below " << below;
            EXPECT_EQ(save(first), "") << above << " instead of " << below;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(OfTwoStatements, PythonSaves,
                         testing::Range(std::size_t{0}, kStatements.size()));

/// What another file runs, or has by then, or a file that comes or goes.
class PythonSave : public testing::TestWithParam<test::Save> {};

TEST_P(PythonSave, LeavesWhatAFreshGraphSays) {
    for (const auto start : {test::Start::extracted, test::Start::restored}) {
        test::leaves_what_a_fresh_graph_says(GetParam(), start);
    }
}

const std::string kGo = "\n\ndef go():\n    run()\n";
const std::string kOpen = "\n\ndef go():\n    tools.open()\n";
const std::string kTools = "def open():\n    return 1\n";

INSTANTIATE_TEST_SUITE_P(
    OfAModuleBetween, PythonSave,
    testing::Values(
        test::Save{"a nearer package of the module's name comes",
                   {{"shop/app/models.py", kRun},
                    {"shop/tests/hub.py", "from app.models import run\n"},
                    {"shop/tests/use.py", "from hub import run\n" + kGo}},
                   {{"app/__init__.py", "LIMIT = 3\n"}}},
        test::Save{"a file beside a package that has the name",
                   {{"pkg/__init__.py", "from lib import tools\n"},
                    {"use.py", "from pkg import tools\n" + kOpen}},
                   {{"pkg/tools.py", kTools}}},
        test::Save{"such a file goes",
                   {{"pkg/__init__.py", "from lib import tools\n"},
                    {"pkg/tools.py", kTools},
                    {"hub.py", "from pkg import *\n"},
                    {"use.py", "from hub import tools\n" + kOpen}},
                   {{"pkg/tools.py", ""}}},
        test::Save{"what a star takes is listed otherwise",
                   {{"pkg/__init__.py", "from .impl import *\n"},
                    {"pkg/impl.py", "__all__ = [\"run\"]\n\n\n" + kRun},
                    {"use.py", "from pkg import run\n" + kGo}},
                   {{"pkg/impl.py", "__all__ = [\"LIMIT\"]\nLIMIT = 3\n\n\n" + kRun}}},
        test::Save{
            "a list that no more says all",
            {{"pkg/__init__.py", kRun + "from .impl import *\n"},
             {"pkg/impl.py", "__all__ = [\"LIMIT\"]\nLIMIT = 3\n\n\n" + kRun},
             {"use.py", "from pkg import run\n" + kGo}},
            {{"pkg/impl.py", "__all__ = [\"LIMIT\"]\n__all__ += more()\nLIMIT = 3\n\n\n" + kRun}}},
        test::Save{"a module that the file calls by its folder too from now on",
                   {{"app/store.py", kRun + "LIMIT = 3\n"},
                    {"app/main.py", "from store import run\n"},
                    {"use.py", "from app.main import run\n" + kGo}},
                   {{"app/main.py", "from store import run\nfrom app.store import LIMIT\n"}}},
        test::Save{"two modules import each other from now on",
                   {{"app/__init__.py", "from lib import run\nfrom .far import LIMIT\n\n\n" + kRun},
                    {"app/far.py", "LIMIT = 3\n"},
                    {"views.py", "from app import run\n" + kGo}},
                   {{"app/far.py", "import views\n\nLIMIT = 3\n"}}},
        test::Save{"and they do by a file that comes",
                   {{"app/__init__.py", "from lib import run\nfrom .far import LIMIT\n\n\n" + kRun},
                    {"app/far.py", "from .near import LIMIT\n"},
                    {"views.py", "from app import run\n" + kGo}},
                   {{"app/near.py", "import views\n\nLIMIT = 3\n"}}},
        test::Save{"an import that is read further down",
                   {{"app/__init__.py", "import views\nfrom lib import run\n\n\n" + kRun},
                    {"views.py", "from app import run\n" + kGo}},
                   {{"app/__init__.py", "from lib import run\nimport views\n\n\n" + kRun}}}));

/// kit.py has `Box` in one order of its statements, and then in another.
struct PastAClass {
    const char* what;
    std::string before;
    std::string after;
};

class PythonOrder : public testing::TestWithParam<PastAClass> {};

// Who guesses at `x.side` asks each class that has a `side` for its base, by the names that are
// there where the class stands. An import that is moved past it changes no answer yet, but from
// then on who asked waits for where the import leads: here to a lib.py that comes.
TEST_P(PythonOrder, IsAskedForAgain) {
    const auto& [what, before, after] = GetParam();
    test::Project files{{"kit.py", before}, {"use.py", "def go(x):\n    return x.side\n"}};
    test::ExtractedFiles extracted;
    graph::CodeGraph graph(parse::LanguageRegistry::builtin());
    test::load(graph, files, extracted);
    for (const auto& [path, text] :
         {std::pair<std::string, std::string>("kit.py", after), {"lib.py", kBase}}) {
        files[path] = text;
        test::feed(graph, path, text, extracted);
        (void)graph.settle();
        EXPECT_EQ(test::differs(graph, files, {}, extracted), "") << what << ", " << path;
    }
}

/// A class with a `side` that is built on `base`.
std::string box(const std::string& base, const std::string& name = "Box") {
    return "class " + name + "(" + base +
           "):\n    def __init__(self, side):\n        self.side = side\n";
}

INSTANTIATE_TEST_SUITE_P(
    PastAClass, PythonOrder,
    testing::Values(PastAClass{"an import goes above it", box("lib.Base") + "import lib\n",
                               "import lib\n" + box("lib.Base")},
                    PastAClass{"an import goes below it", "import lib\n" + box("lib.Base"),
                               box("lib.Base") + "import lib\n"},
                    PastAClass{"a star goes above it", box("Base") + "from lib import *\n",
                               "from lib import *\n" + box("Base")},
                    PastAClass{"a star goes below it", "from lib import *\n" + box("Base"),
                               box("Base") + "from lib import *\n"},
                    PastAClass{"it goes past one of two",
                               "from far import Base\n" + box("Base") + "from lib import Base\n",
                               "from far import Base\nfrom lib import Base\n" + box("Base")},
                    PastAClass{"it changes places with another",
                               box("lib.Base") + "import lib\n" + box("lib.Base", "Door"),
                               box("lib.Base", "Door") + "import lib\n" + box("lib.Base")}));

} // namespace
