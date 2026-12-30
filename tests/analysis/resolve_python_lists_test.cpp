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
    ::testing::Values(star("a name that is taken off the list",
                           kRun + "__all__ = [\"run\"]\ndel __all__[0]\n", "", "own.py:run",
                           "candidate"),
                      star("and what has it", kRun + "__all__ = [\"run\"]\ndel __all__[0]\n", "",
                           "a.py:run", "candidate"),
                      star("a name that a call adds, whose value is kept",
                           "__all__ = []\n\n\n" + kRun + "ignored = __all__.append(\"run\")\n", "",
                           "a.py:run", "candidate"),
                      // b's list takes the place of a's own.
                      star("a list that a star brings", "__all__ = []\nfrom b import *\n", kWhole,
                           "b.py:run", "candidate"),
                      star("and what it leaves out",
                           "from b import *\n\n\ndef stop():\n    return 1\n", kWhole,
                           "own.py:stop", "candidate"),
                      star("one that a module between them hands on",
                           "__all__ = []\nfrom mid import *\n", kWhole, "b.py:run", "candidate"),
                      star("a list below the star is the module's own",
                           "from b import *\n__all__ = []\n", kWhole, "own.py:run", "certain")));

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

} // namespace
