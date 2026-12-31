// What `from b import *` and `from pkg import x` bring where a module says more than one thing of
// it: an `__all__` that is changed, one that a star replaces, a name of a package that a file of it
// has too. Each of these Python was asked for.
#include "edge_cases.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonLists : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonLists, AreWhatIsLeftOfThem) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kRun = "def run():\n    return 1\n\n\n";
const std::string kUse =
    "from own import run, stop\nfrom a import *\n\n\ndef go():\n    run()\n    stop()\n";

/// `go` runs `run` and `stop`, which own.py has and then what a star of `a` brings.
EdgeCase star(const char* what, const std::string& a, const std::string& b, const std::string& to,
              const std::string& expected) {
    return {what,
            {{"own.py", kRun + "def stop():\n    return 1\n"},
             {"a.py", a},
             {"b.py", b},
             {"mid.py", "from b import *\n"},
             {"use.py", kUse}},
            "use.py:go",
            to,
            expected};
}

const std::string kWhole = "__all__ = [\"__all__\", \"run\"]\n\n\n" + kRun;

INSTANTIATE_TEST_SUITE_P(
    OfAStar, PythonLists,
    ::testing::Values(
        star("a name that is taken off the list", kRun + "__all__ = [\"run\"]\ndel __all__[0]\n",
             "", "own.py:run", "candidate"),
        star("and what has it", kRun + "__all__ = [\"run\"]\ndel __all__[0]\n", "", "a.py:run",
             "candidate"),
        star("a name that a call adds, whose value is kept",
             "__all__ = []\n\n\n" + kRun + "ignored = __all__.append(\"run\")\n", "", "a.py:run",
             "candidate"),
        star("a name that a function may add", "__all__ = []\n\n\n" + kRun + "fill(__all__)\n", "",
             "a.py:run", "candidate"),
        star("or one that is given the list by a name",
             "__all__ = []\n\n\n" + kRun + "fill(names=__all__)\n", "", "a.py:run", "candidate"),
        star("a name that is added by another name of the list",
             "__all__ = names = []\n\n\n" + kRun + "names.append(\"run\")\n", "", "a.py:run",
             "candidate"),
        star("by one that it is given later",
             "__all__ = []\nnames = __all__\n\n\n" + kRun + "names.append(\"run\")\n", "",
             "a.py:run", "candidate"),
        star("by one that may be the list",
             "__all__ = []\nnames = __all__ if FAST else []\n\n\n" + kRun +
                 "names.append(\"run\")\n",
             "", "a.py:run", "candidate"),
        star("or is it otherwise",
             "__all__ = []\nnames = [] if FAST else __all__\n\n\n" + kRun +
                 "names.append(\"run\")\n",
             "", "a.py:run", "candidate"),
        star("or stands for nothing",
             "__all__ = []\nnames = MORE or __all__\n\n\n" + kRun + "names.append(\"run\")\n", "",
             "a.py:run", "candidate"),
        star("or in a table", "__all__ = []\nTABLE = {\"names\": __all__}\n\n\n" + kRun, "",
             "a.py:run", "candidate"),
        star("a list that is only read",
             "__all__ = []\nCOUNT = len(__all__)\nEACH = sorted(__all__, key=str)\n"
             "\n\ndef __dir__():\n    return __all__\n\n\n" +
                 kRun,
             "", "own.py:run", "certain"),
        // Python's `len` reads it. What a file calls so may do anything.
        star("a list that is read by a name that the file has",
             "__all__ = []\n\n\n" + kRun +
                 "def len(names):\n    names.append(\"run\")\n\n\nlen(__all__)\n",
             "", "a.py:run", "candidate"),
        star("by one that it imports",
             "from b import sorted\n\n__all__ = []\nsorted(__all__)\n\n\n" + kRun,
             "def sorted(names):\n    names.append(\"run\")\n", "a.py:run", "candidate"),
        star("by one that a star may bring",
             "from b import *\n\n__all__ = []\nsorted(__all__)\n\n\n" + kRun,
             "def sorted(names):\n    names.append(\"run\")\n", "a.py:run", "candidate"),
        star("by a method that is called as a text's",
             "from b import tills\n\n__all__ = []\ntills.join(__all__)\n\n\n" + kRun,
             "tills = make()\n", "a.py:run", "candidate"),
        star("a list that a text joins", "__all__ = []\nprint(\", \".join(__all__))\n\n\n" + kRun,
             "", "own.py:run", "certain"),
        star("a list that goes to another name in the next line",
             "__all__ = []\nnames = \\\n    __all__\n\n\n" + kRun + "names.append(\"run\")\n", "",
             "a.py:run", "candidate"),
        star("a tuple, which nobody adds to",
             "__all__ = ()\nnames = __all__\nfill(__all__)\n\n\n" + kRun, "", "own.py:run",
             "certain"),
        star("a tuple that a star's list takes the place of, which is added to",
             "__all__ = ()\nfrom b import *\n__all__.append(\"run\")\n\n\n" + kRun,
             "__all__ = [\"__all__\"]\n", "a.py:run", "candidate"),
        // b's list takes the place of a's own.
        star("a list that a star brings", "__all__ = []\nfrom b import *\n", kWhole, "b.py:run",
             "candidate"),
        star("and what it leaves out", "from b import *\n\n\ndef stop():\n    return 1\n", kWhole,
             "own.py:stop", "candidate"),
        star("one that a module between them hands on", "__all__ = []\nfrom mid import *\n", kWhole,
             "b.py:run", "candidate"),
        star("a list below the star is the module's own", "from b import *\n__all__ = []\n", kWhole,
             "own.py:run", "certain")));

/// `use` takes `run` of `a` by way of pkg/x.py, which `a` runs above its own if `init`, what the
/// package says, has no `x`: then it is a library's.
EdgeCase hidden(const char* what, const std::string& init, const std::string& expected) {
    return {what,
            {{"pkg/__init__.py", init},
             {"pkg/x.py", "from a import run\n"},
             {"a.py", "from lib import run\nfrom pkg import x\n\n\n" + kRun},
             {"use.py", "from pkg.x import run\n\n\ndef go():\n    run()\n"}},
            "use.py:go",
            "a.py:run",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfAPackage, PythonLists,
    ::testing::Values(hidden("the package has none", "", "candidate"),
                      hidden("it has a value", "x = 1\n", "certain"),
                      hidden("it has a function", "def x():\n    return 1\n", "certain"),
                      hidden("it may have one", "if FAST:\n    x = 1\n", "candidate"),
                      hidden("it had one", "x = 1\ndel x\n", "candidate"),
                      // `a` may run in the middle of `far`, when there is no `x` yet.
                      hidden("it has one below an import", "import far\n\nx = 1\n", "candidate")));

/// views.py takes all that `kit` has, which reads views.py above its `__all__`, and may have a
/// class `run` of its own; kit/run.py is a file that something ran before.
EdgeCase half_read(const char* what, const std::string& kit, const std::string& to,
                   const std::string& expected) {
    return {what,
            {{"kit/__init__.py", kit},
             {"kit/run.py", "def open():\n    return 1\n"},
             {"views.py", "from kit import *\n\nif FAST:\n    class run:\n"
                          "        def open():\n            return 2\n\n\n"
                          "def go():\n    run.open()\n"}},
            "views.py:go",
            to,
            expected};
}

// Before Python is at the list there is none, and the star brings every name that is there by then.
INSTANTIATE_TEST_SUITE_P(
    BeforeTheList, PythonLists,
    ::testing::Values(half_read("the class of the module",
                                "import views\n\n__all__ = [\"LIMIT\"]\n", "views.py:run.open",
                                "candidate"),
                      half_read("the file of the package",
                                "import views\n\n__all__ = [\"LIMIT\"]\n", "kit/run.py:open",
                                "candidate"),
                      half_read("the file, below the list", "__all__ = [\"LIMIT\"]\nimport views\n",
                                "kit/run.py:open", "none"),
                      half_read("the class, where nothing reads it so", "__all__ = [\"LIMIT\"]\n",
                                "views.py:run.open", "certain")));

} // namespace
