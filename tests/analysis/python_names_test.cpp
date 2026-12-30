// What the extraction says of the statements that bind a name at the top of a Python module
// (python_names.hpp): each form that Python has for it, and what `__all__` lists.
#include "analysis/extract/python_names.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>

namespace {

using namespace ulsp::analysis;
using By = extract::TopBinding::By;

struct Bound {
    const char* text;
    /// What binds `run`, in order; with a `?` where it may not, or not yet.
    const char* by;
};

void PrintTo(const Bound& b, std::ostream* out) {
    *out << b.text;
}

class PythonTopNames : public ::testing::TestWithParam<Bound> {};

std::string bindings(const extract::FileFacts& facts) {
    std::string out;
    for (const auto& each : extract::TopNames(facts).of("run")) {
        out += out.empty() ? "" : " ";
        switch (each.by) {
        case By::definition:
            out += "def";
            break;
        case By::variable:
            out += each.end == 0 ? "typed" : "var";
            break;
        case By::value:
            out += "=";
            break;
        case By::file:
            out += "file";
            break;
        case By::import:
            out += "import";
            break;
        case By::package:
            out += "package";
            break;
        case By::star:
            out += "*";
            break;
        }
        out += each.sure ? "" : "?";
    }
    return out;
}

TEST_P(PythonTopNames, HaveEachStatementThatBindsOne) {
    const auto facts = test::extract("python", GetParam().text);
    EXPECT_EQ(bindings(facts), GetParam().by);
}

INSTANTIATE_TEST_SUITE_P(
    OfOneName, PythonTopNames,
    ::testing::Values(
        Bound{"def run():\n    pass\n", "def"}, Bound{"class run:\n    pass\n", "def"},
        Bound{"run = wrap()\n", "var"}, Bound{"run: object = wrap()\n", "var"},
        Bound{"run: object\n", "typed?"}, Bound{"if FAST:\n    def run():\n        pass\n", "def?"},
        Bound{"if FAST:\n    run = wrap()\n", "=?"},
        Bound{"run = wrap()\nif FAST:\n    run = other()\n", "var var?"},
        Bound{"def run():\n    pass\n\n\nrun = wrap(run)\n", "def var"},
        Bound{"def run():\n    pass\n\n\nif FAST:\n    run = wrap(run)\n", "def =?"},
        Bound{"if FAST:\n    run = None\n", ""}, Bound{"run, go = pair()\n", "=?"},
        Bound{"(run, go) = pair()\n", "=?"}, Bound{"[run, go] = pair()\n", "=?"},
        Bound{"go, *run = pair()\n", "=?"}, Bound{"for run in every():\n    pass\n", "=?"},
        Bound{"for i, run in every():\n    pass\n", "=?"},
        Bound{"with wrap() as run:\n    pass\n", "=?"},
        Bound{"with wrap() as (run, go):\n    pass\n", "=?"},
        Bound{"try:\n    pass\nexcept KeyError as run:\n    pass\n", "=?"},
        Bound{"if (run := wrap()):\n    pass\n", "=?"},
        Bound{"def run():\n    pass\n\n\ndel run\n", "def =?"},
        Bound{"def run():\n    pass\n\n\nrun += 1\n", "def =?"},
        // By `global run` it is the module's, at any time.
        Bound{"def go():\n    global run\n    run = wrap()\n", "=?"},
        Bound{"def go():\n    global run\n    if run is None:\n        run, x = pair()\n", "=?"},
        Bound{"def go():\n    global run\n    run = wrap()\n\n\nrun = None\n", "var var?"},
        Bound{"class Till:\n    def go(self):\n        global run\n        run = wrap()\n", "=?"},
        Bound{"def go():\n    global tick\n    run = wrap()\n", ""},
        Bound{"def go():\n    global run\n\n    def far():\n        run = wrap()\n", ""},
        // Of a function's own, a class's and a comprehension's nothing is the module's.
        Bound{"def go():\n    run, x = pair()\n    for run in x:\n        pass\n", ""},
        Bound{"class Till:\n    if FAST:\n        run = wrap()\n", ""},
        Bound{"go = [run for run in every()]\n", ""}, Bound{"go = lambda run: run\n", ""},
        Bound{"go = lambda *run: run\n", ""}, Bound{"go = lambda x, *run, **y: run\n", ""},
        Bound{"def go(run, x=1):\n    pass\n", ""}, Bound{"def go(*run):\n    pass\n", ""},
        Bound{"def go(x, *run: object, **y):\n    pass\n", ""},
        Bound{"def go((run, x)):\n    pass\n", ""},
        // A default is read where the function stands.
        Bound{"def go(x=(run := wrap())):\n    pass\n", "=?"}, Bound{"[go, *run] = pair()\n", "=?"},
        Bound{"def go(x=(run := wrap())):\n    global tick\n", "=?"},
        Bound{"def go(x=(run := wrap())):\n    global run\n    run = x\n", "=? =?"},
        Bound{"(go, *run) = pair()\n", "=?"}, Bound{"for go, *run in every():\n    pass\n", "=?"},
        Bound{"go = run = wrap()\n", "=?"},
        Bound{"with wrap() as go, wrap() as run:\n    pass\n", "=?"},
        Bound{"def run():\n    pass\n\n\ndel (go, run)\n", "def =?"},
        Bound{"def run():\n    pass\n\n\ndel (run)\n", "def =?"},
        // `:=` in a comprehension is of what is around that, in a lambda its own.
        Bound{"go = [run := x for x in every()]\n", "=?"}, Bound{"go(run := wrap())\n", "=?"},
        Bound{"go = lambda: (run := wrap())\n", ""},
        Bound{"def go():\n    if run := wrap():\n        pass\n", ""},

        Bound{"from kit import run\n", "import"}, Bound{"from kit import go as run\n", "import"},
        Bound{"import run\n", "import"}, Bound{"import kit.run as run\n", "import"},
        Bound{"import run.tills\n", "package"}, Bound{"import kit.run\n", ""},
        Bound{"from kit import *\n", "*"},
        Bound{"try:\n    from kit import run\nexcept ImportError:\n    pass\n", "import?"},
        Bound{"def go():\n    from kit import run\n", ""},
        Bound{"def go():\n    global run\n    from kit import run\n", "import?"},
        Bound{"from kit import *\nfrom kit import run\n\n\ndef run():\n    pass\n",
              "* import def"}));

struct List {
    const char* text;
    extract::Listed run;
};

void PrintTo(const List& l, std::ostream* out) {
    *out << l.text;
}

class PythonListed : public ::testing::TestWithParam<List> {};

TEST_P(PythonListed, IsToldOfOnePlainListOfNames) {
    const auto facts = test::extract("python", GetParam().text);
    EXPECT_EQ(static_cast<int>(extract::TopNames(facts).lists("run")),
              static_cast<int>(GetParam().run));
}

using extract::Listed;

INSTANTIATE_TEST_SUITE_P(
    OfAll, PythonListed,
    ::testing::Values(
        List{"LIMIT = 3\n", Listed::nothing}, List{"__all__ = [\"run\", 'go']\n", Listed::yes},
        List{"__all__ = ('go',  # the one\n           \"run\")\n", Listed::yes},
        List{"__all__: list[str] = [\"run\"]\n", Listed::yes},
        List{"__all__ = [\"go\"]\n", Listed::no}, List{"__all__ = []\n", Listed::no},
        List{"__all__ = [\"go\"] + more\n", Listed::untold},
        List{"__all__ = [\"go\", *more]\n", Listed::untold},
        List{"__all__ = [\"go\", name]\n", Listed::untold},
        List{"__all__ = [\"r\" \"un\"]\n", Listed::untold},
        List{"__all__ = [\"\\x72un\"]\n", Listed::untold},
        List{"__all__ = [each for each in more]\n", Listed::untold},
        List{"__all__ = more\n", Listed::untold}, List{"__all__ = (\"run\")\n", Listed::untold},
        List{"__all__ = \"go\", \"run\"\n", Listed::untold},
        List{"__all__ = [\"go\"]\n__all__ += more\n", Listed::untold},
        List{"__all__ = [\"go\"]\n__all__.append(name)\n", Listed::untold},
        List{"__all__ = [\"go\"]\n__all__[0] = name\n", Listed::untold},
        List{"__all__ = [\"run\"]\ndel __all__[0]\n", Listed::untold},
        List{"__all__ = [\"run\"]\ndel (__all__[0])\n", Listed::untold},
        List{"__all__ = [\"run\", \"go\"]\nlast, __all__[0] = pair()\n", Listed::untold},
        List{"__all__ = [\"run\"]\nfor __all__[0] in every():\n    pass\n", Listed::untold},
        List{"__all__ = []\nignored = __all__.append(\"run\")\n", Listed::untold},
        List{"__all__ = [\"run\"]\nprint(__all__.pop())\n", Listed::untold},
        List{"__all__ = []\n[__all__.append(each) for each in more]\n", Listed::untold},
        List{"__all__ = []\nadd = lambda f: __all__.append(f.__name__)\n", Listed::untold},
        List{"__all__ = []\nadd = __all__.append\n", Listed::untold},
        List{"__all__ = []\n__all__ .append(\"run\")\n", Listed::untold},
        List{"__all__ = []\n__all__ \\\n    .append(\"run\")\n", Listed::untold},
        List{"__all__ = []\n(__all__  # and\n .append(\"run\"))\n", Listed::untold},
        List{"__all__ = []\n(__all__).append(\"run\")\n", Listed::untold},
        List{"__all__ = [\"run\"]\ndel (__all__)[0]\n", Listed::untold},
        List{"__all__ = [\"run\"]\nnames = __all__.copy()\n", Listed::yes},
        List{"__all__ = [\"go\"]\n\n\ndef __dir__():\n    return sorted(__all__)\n", Listed::no},
        List{"__all__ = [\"go\"]\n__all__ = [\"run\"]\n", Listed::untold},
        List{"if FAST:\n    __all__ = [\"go\"]\n", Listed::untold},
        List{"__all__ = [\"go\"]\n\n\ndef add(name):\n    __all__.append(name)\n", Listed::untold},
        List{"__all__ = [\"go\"]\nfrom kit import __all__\n", Listed::untold},
        List{"__all__ = [\"go\"]\nfrom kit import *\n", Listed::no}));

} // namespace
