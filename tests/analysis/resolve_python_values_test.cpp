// A value beside a function, a class or an import of the name in a Python module; a stand-in for a
// module; and a path that goes through a class, a file or a library. Each row says what Python
// runs.
#include "edge_cases.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonValues : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonValues, AreWhatPythonRuns) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kRun = "def run():\n    return 1\n\n\n";
const std::string kTill = "class Till:\n    @staticmethod\n    def make():\n        return 1\n\n\n";
const std::string kGo = "\n\ndef go():\n    run()\n";
const std::string kMake = "\n\ndef go():\n    Till.make()\n";

/// `go` of `from` runs the `run` of a.py, whose text that is.
EdgeCase runs(const char* what, const std::string& text, const std::string& expected,
              const std::string& from = "a.py") {
    return {what,
            {{"a.py", text + kGo}, {"k.py", kRun}, {"use.py", "from a import run\n" + kGo}},
            from + ":go",
            "a.py:run",
            expected};
}

/// `go` of `from` calls `Till.make`, of the class in a.py.
EdgeCase makes(const char* what, const std::string& text, const std::string& expected,
               const std::string& from = "a.py") {
    return {what,
            {{"a.py", text + kMake}, {"use.py", "import a\n\n\ndef go():\n    a.Till.make()\n"}},
            from + ":go",
            "a.py:Till.make",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    BesideADefinition, PythonValues,
    ::testing::Values(
        runs("a value below it", kRun + "run = other()\n", "candidate"),
        runs("and in another file", kRun + "run = other()\n", "candidate", "use.py"),
        // What `wrap` gives runs, which may call the function or not.
        runs("one made of it", kRun + "run = wrap(run)\n", "candidate"),
        runs("a value above it", "run = other()\n\n\n" + kRun, "certain"),
        runs("a definition that may not run, below a value",
             "run = other()\nif FAST:\n    def run():\n        return 1\n", "candidate"),
        runs("and above one", "if FAST:\n    def run():\n        return 1\nrun = other()\n",
             "candidate"),
        runs("a value that a function gives",
             kRun + "def set():\n    global run\n    run = other\n", "candidate"),
        runs("and in another file", kRun + "def set():\n    global run\n    run = other\n",
             "candidate", "use.py"),
        runs("a function's own value", kRun + "def set():\n    run = other\n    return run\n",
             "certain"),
        runs("a type and no value", kRun + "run: object\n", "certain"),
        // Both are the variable, and one of them is what is called.
        runs("two values", "run = first()\nrun = second()\n", "candidate"),
        runs("and in another file", "run = first()\nrun = second()\n", "candidate", "use.py"),
        EdgeCase{"and by the whole name of the module",
                 {{"a.py", "run = first()\nrun = second()\n"},
                  {"use.py", "import a\n\n\ndef go():\n    a.run()\n"}},
                 "use.py:go",
                 "a.py:run",
                 "candidate"},
        makes("a class, below it a value", kTill + "Till = other()\n", "candidate"),
        makes("and in another file", kTill + "Till = other()\n", "candidate", "use.py"),
        makes("a class, below it another one", kTill + "class Desk:\n    pass\n\n\nTill = Desk\n",
              "candidate"),
        makes("a class below a value", "Till = None\n\n\n" + kTill, "certain"),
        makes("a class, below it a type and no value", kTill + "Till: object\n", "certain"),
        makes("a type and no value, below it a class", "Till: object\n\n\n" + kTill, "certain"),
        makes("and in another file", "Till: object\n\n\n" + kTill, "certain", "use.py"),
        EdgeCase{"an import, below it a function that gives a value",
                 {{"k.py", kRun},
                  {"a.py",
                   "from k import run\n\n\ndef set():\n    global run\n    run = other\n" + kGo}},
                 "a.py:go",
                 "k.py:run",
                 "candidate"}));

/// `db.run()` of a module `db`, or else of what `other` makes of the name.
EdgeCase stands_in(const char* what, const std::string& other, const std::string& expected) {
    return {what,
            {{"db.py", kRun},
             {"use.py", "try:\n    import db\nexcept ImportError:\n" + other +
                            "\n\ndef go():\n    db.run()\n"}},
            "use.py:go",
            "db.py:run",
            expected};
}

const std::string kStand = "\n    class _Db:\n        limit = 1\n\n    db = _Db()\n";

INSTANTIATE_TEST_SUITE_P(
    AStandIn, PythonValues,
    ::testing::Values(
        stands_in("without the function", kStand, "certain"),
        stands_in("with it",
                  "\n    class _Db:\n        def run(self):\n            return 2\n\n"
                  "    db = _Db()\n",
                  "candidate"),
        // `db += 1`, `for db in all`: nobody says what has the function then.
        stands_in("and one more value", kStand + "for db in every():\n    pass\n", "candidate"),
        stands_in("and a function that gives another",
                  kStand + "\n\ndef set():\n    global db\n    db = other()\n", "candidate"),
        EdgeCase{"where a star may bring the module",
                 {{"pkg/__init__.py", "from . import db\n"},
                  {"pkg/db.py", kRun},
                  {"use.py", "try:\n    from pkg import *\nexcept ImportError:\n"
                             "\n    class _Db:\n        def run(self):\n            return 2\n\n"
                             "    db = _Db()\n\n\ndef go():\n    db.run()\n"}},
                 "use.py:go",
                 "use.py:_Db.run",
                 "candidate"},
        EdgeCase{
            "that is the only value there is",
            {{"use.py", "if FAST:\n\n    class _Db:\n        def run(self):\n"
                        "            return 2\n\n    db = _Db()\n\n\ndef go():\n    db.run()\n"}},
            "use.py:go",
            "use.py:_Db.run",
            "certain"},
        EdgeCase{"a class of the name that stands below the import",
                 {{"a.py", kTill}, {"use.py", "from a import Till\n\n\n" + kTill + kMake}},
                 "use.py:go",
                 "use.py:Till.make",
                 "certain"},
        EdgeCase{"a class of the name where the import fails",
                 {{"a.py", kTill},
                  {"use.py", "try:\n    from a import Till\nexcept ImportError:\n"
                             "    class Till:\n        @staticmethod\n        def make():\n"
                             "            return 2\n" +
                                 kMake}},
                 "use.py:go",
                 "a.py:Till.make",
                 "candidate"}));

/// `go` calls `call` of a class Low that is built on `Till`, a.py's or what `other` says.
EdgeCase built_on(const char* what, const std::string& other, const std::string& call,
                  const std::string& expected) {
    return {what,
            {{"a.py", "class Till:\n    def me(self):\n        return 1\n\n    @staticmethod\n"
                      "    def open():\n        return 1\n"},
             {"b.py", "class Till:\n    pass\n"},
             {"use.py", "try:\n    from a import Till\nexcept ImportError:\n    " + other +
                            "\n\n\nclass Low(Till):\n    pass\n\n\ndef go():\n    " + call + "\n"}},
            "use.py:go",
            call.ends_with("open()") ? "a.py:Till.open" : "a.py:Till.me",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    ABaseThatIsAGuess, PythonValues,
    ::testing::Values(built_on("a method", "Till = object", "Low().me()", "candidate"),
                      built_on("of the class", "Till = object", "Low.open()", "candidate"),
                      built_on("of one of two classes", "from b import Till", "Low().me()",
                               "candidate"),
                      EdgeCase{"a base that is proven, and has none of the name",
                               {{"a.py", "class Till:\n    pass\n"},
                                {"b.py", "class Desk:\n    @staticmethod\n    def open():\n"
                                         "        return 1\n"},
                                {"use.py", "from a import Till\n\n\nclass Low(Till):\n    pass\n"
                                           "\n\ndef go():\n    Low.open()\n"}},
                               "use.py:go",
                               "b.py:Desk.open",
                               "none"}));

/// `text` calls the `make` of a class Till, which a file here has that nothing in it names.
EdgeCase unnamed(const char* what, const std::string& text, const std::string& expected) {
    return {what,
            {{"pkg/__init__.py", ""},
             {"pkg/till.py", kTill},
             {"pkg/given.py", "from lib import Till\n"},
             {"pkg/every.py", "from lib import *\n"},
             {"use.py", text + kMake}},
            "use.py:go",
            "pkg/till.py:Till.make",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    AnotherClassOfTheName, PythonValues,
    ::testing::Values(unnamed("a library's, by a module here",
                              "from pkg.given import Till\nimport pkg.till\n", "none"),
                      unnamed("a library's, by its star here",
                              "from pkg.every import Till\nimport pkg.till\n", "none"),
                      unnamed("a library's star",
                              "from lib import *\n\n\ndef set():\n    global TILL\n"
                              "    from pkg.till import TILL as Till\n",
                              "none"),
                      unnamed("nobody gives it", "import pkg.till\n", "candidate"),
                      unnamed("a star here", "from pkg.till import *\n", "certain")));

const std::string kClient =
    "class Client:\n    @staticmethod\n    def make():\n        return 1\n\n"
    "    def send(self):\n        return 1\n";

/// `text` uses the `Client` of a library that compat.py hands on, and not the one of other.py.
EdgeCase handed_on(const char* what, const std::string& text, const std::string& to,
                   const std::string& expected = "none") {
    return {what,
            {{"compat.py", "from redis import Client\n"},
             {"other.py", kClient},
             {"use.py", "from compat import Client\nimport compat\n\n\n" + text}},
            "use.py:go",
            "other.py:Client." + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    ALibrarysClassByAModuleHere, PythonValues,
    ::testing::Values(
        handed_on("a method of the class", "def go():\n    Client.make()\n", "make"),
        handed_on("one of an object", "def go():\n    Client().send()\n", "send"),
        // What a call gives that is not read here may be anything, as `c = redis.Client()` is.
        handed_on("of a variable", "def go():\n    c = Client()\n    c.send()\n", "send",
                  "candidate"),
        handed_on("of a parameter", "def go(c: Client):\n    c.send()\n", "send")));

const std::string kOpen = "def open():\n    return 1\n";
const std::string kDb = "class _Db:\n    def open(self):\n        return 1\n\n\n";
const std::string kOr = "try:\n    from lib import db\nexcept ImportError:\n    db = ";
const std::string kOpens = "\n\n\ndef go():\n    db.open()\n";

/// `go` of a.py, whose text that is, calls `db.open()`; far.py and compat.py have an `open` too.
EdgeCase stands_in(const char* what, const std::string& text, const std::string& to,
                   const std::string& expected) {
    return {what,
            {{"far.py", "class Far:\n    def open(self):\n        return 1\n"},
             {"compat.py", kDb + "if FAST:\n    db = _Db()\n"},
             {"a.py", text + kOpens}},
            "a.py:go",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    WhatStandsInForALibrarys, PythonValues,
    ::testing::Values(
        stands_in("one of a class here", kDb + kOr + "_Db()", "a.py:_Db.open", "candidate"),
        stands_in("which no other file has a say in", kDb + kOr + "_Db()", "far.py:Far.open",
                  "none"),
        stands_in("below a function of the name", "def db():\n    pass\n\n\n" + kDb + kOr + "_Db()",
                  "a.py:_Db.open", "candidate"),
        stands_in("None", kDb + kOr + "None", "a.py:_Db.open", "none"),
        stands_in("what nobody here knows", kOr + "other()", "far.py:Far.open", "none"),
        stands_in("one of another module, below the library's",
                  "from lib import db\nfrom compat import db", "compat.py:_Db.open", "candidate"),
        stands_in("and above one of its own",
                  "from lib import db\ntry:\n    from compat import db\nexcept ImportError:\n"
                  "    class _None:\n        pass\n\n    db = _None()\n",
                  "compat.py:_Db.open", "candidate"),
        stands_in("and by a star", "from lib import db\nfrom compat import *", "compat.py:_Db.open",
                  "candidate"),
        // Read while the module is: the library's is not bound yet, and of two values nobody says
        // which it is.
        EdgeCase{"above the library's",
                 {{"a.py", kDb + "if FAST:\n    db = _Db()\n\n\nclass Early:\n"
                                 "    got = db.open()\n\n\ndb = (lambda: 1)\n"
                                 "from lib import db\n"}},
                 "a.py:Early.got",
                 "a.py:_Db.open",
                 "candidate"},
        EdgeCase{"beside a function and a file of the name",
                 {{"shop/__init__.py",
                   "def db():\n    pass\n\n\n" + kDb + "if FAST:\n    db = _Db()" + kOpens},
                  {"shop/db.py", kOpen}},
                 "shop/__init__.py:go",
                 "shop/__init__.py:_Db.open",
                 "candidate"}));

/// `go` of `text` calls `run()`, and a.py has one.
EdgeCase in_function(const char* what, const std::string& text, const std::string& from,
                     const std::string& to, const std::string& expected) {
    return {what, {{"a.py", kRun}, {"use.py", text}}, "use.py:" + from, to, expected};
}

const std::string kTakes = kRun + "def go():\n    from a import run\n    run()\n";
const std::string kEither = "def go():\n    if FAST:\n        from a import run\n    else:\n"
                            "        def run():\n            return 2\n    run()\n";
const std::string kNearer = "def go():\n    def run():\n        return 2\n\n    def deep():\n"
                            "        from a import run\n        run()\n    deep()\n";
const std::string kFurther = "def go():\n    from a import run\n\n    def deep():\n"
                             "        def run():\n            return 2\n        run()\n"
                             "    deep()\n";

INSTANTIATE_TEST_SUITE_P(
    InAFunction, PythonValues,
    ::testing::Values(
        in_function("its import hides the module's", kTakes, "go", "a.py:run", "certain"),
        in_function("which is none then", kTakes, "go", "use.py:run", "none"),
        in_function("also of a library", kRun + "def go():\n    from lib import run\n    run()\n",
                    "go", "use.py:run", "none"),
        in_function("and in the function of the name",
                    "def run():\n    from a import run\n    return run()\n", "run", "a.py:run",
                    "certain"),
        in_function("a class of the name",
                    kTill + "def go():\n    from a import Till\n    Till()\n", "go", "use.py:Till",
                    "none"),
        in_function("an import or a function", kEither, "go", "a.py:run", "candidate"),
        in_function("and the other", kEither, "go", "use.py:go.run", "candidate"),
        in_function("an import further in", kNearer, "go.deep", "a.py:run", "certain"),
        in_function("which hides the function", kNearer, "go.deep", "use.py:go.run", "none"),
        in_function("a function further in", kFurther, "go.deep", "use.py:go.deep.run",
                    "certain")));

const std::string kStatic = "    @staticmethod\n    def open():\n        return 1\n";

INSTANTIATE_TEST_SUITE_P(
    ByAPath, PythonValues,
    ::testing::Values(
        EdgeCase{"a class called as its file hides the file's function",
                 {{"shop/__init__.py", "from .tills import tills\n"},
                  {"shop/tills.py", "class tills:\n" + kStatic + "\n\n" + kOpen},
                  {"use.py", "import shop.tills\n\n\ndef go():\n    shop.tills.open()\n"}},
                 "use.py:go",
                 "shop/tills.py:open",
                 "none"},
        EdgeCase{"what a package has of it, by the package alone",
                 {{"shop/__init__.py", "from .tills import tills\n"},
                  {"shop/tills.py", "class tills:\n" + kStatic + "\n\n" + kOpen},
                  {"use.py", "import shop\n\n\ndef go():\n    shop.tills.open()\n"}},
                 "use.py:go",
                 "shop/tills.py:tills.open",
                 "certain"},
        EdgeCase{"a function called as its file has none",
                 {{"shop/__init__.py", "from .tills import tills\n"},
                  {"shop/tills.py", "def tills():\n    return 1\n\n\n" + kOpen},
                  {"use.py", "import shop.tills\n\n\ndef go():\n    shop.tills.open()\n"}},
                 "use.py:go",
                 "shop/tills.py:open",
                 "candidate"},
        EdgeCase{"a file that a function of the package may put another for",
                 {{"shop/__init__.py", "def set():\n    global tills\n    from lib import tills\n"},
                  {"shop/tills.py", kOpen},
                  {"use.py", "import shop.tills\n\n\ndef go():\n    shop.tills.open()\n"}},
                 "use.py:go",
                 "shop/tills.py:open",
                 "candidate"},
        EdgeCase{"a library's module that a package hands on",
                 {{"shop/__init__.py", "import lib as tills\n"},
                  {"far.py", kOpen},
                  {"use.py", "import far\nimport shop\n\n\ndef go():\n    shop.tills.open()\n"}},
                 "use.py:go",
                 "far.py:open",
                 "none"},
        EdgeCase{"a file of the package that it hands on under another name",
                 {{"shop/__init__.py", "from . import tills as desk\n"},
                  {"shop/tills.py", kOpen},
                  {"use.py", "import shop\n\n\ndef go():\n    shop.desk.open()\n"}},
                 "use.py:go",
                 "shop/tills.py:open",
                 "certain"}));

const std::string kOwnTill = "class Till:\n    def open(self):\n        return 1\n\n\n";
const std::string kOfIt = "def go():\n    it.open()\n";

/// `go` calls `open` of what `text` says `it` is, below a library's star.
EdgeCase below_star(const char* what, const std::string& text, const std::string& expected) {
    return {
        what, {{"a.py", "from lib import *\n\n" + text}}, "a.py:go", "a.py:Till.open", expected};
}

// The module runs from its first line down: above its class Till, `Till` is what the star brings.
INSTANTIATE_TEST_SUITE_P(
    OfAStar, PythonValues,
    ::testing::Values(
        below_star("made above the class", "it = Till()\n\n\n" + kOwnTill + kOfIt, "candidate"),
        below_star("made below it", kOwnTill + "it = Till()\n\n\n" + kOfIt, "certain"),
        below_star("given by a function that is called above its `def`",
                   "it = make()\n\n\n" + kOwnTill + "def make():\n    return Till()\n\n\n" + kOfIt,
                   "candidate"),
        below_star("made by a function that stands above the class, and runs once it is there",
                   "def make():\n    return Till()\n\n\n" + kOwnTill + "it = make()\n\n\n" + kOfIt,
                   "certain")));

/// What `go` calls, whose head stands between a star of lib.py, which has a Till, and the Till of
/// its own file.
EdgeCase in_a_head(const char* what, const std::string& head, const std::string& to,
                   const std::string& expected) {
    return {what,
            {{"lib.py", kOwnTill},
             {"a.py", "from lib import *\n\n\n" + head + "    return 1\n\n\n" + kOwnTill}},
            "a.py:go",
            to + ":Till.open",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfAStarInAHead, PythonValues,
    ::testing::Values(in_a_head("a default is read where it stands", "def go(one=Till().open()):\n",
                                "lib.py", "certain"),
                      in_a_head("and is not of the class below", "def go(one=Till().open()):\n",
                                "a.py", "none"),
                      in_a_head("the body is read once the class is there",
                                "def go():\n    Till().open()\n", "a.py", "certain")));

} // namespace
