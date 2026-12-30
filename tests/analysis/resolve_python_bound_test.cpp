// What a Python module has by a name that several of its statements bind: the one that runs last
// says it, for code in a function as for another file once the module is read, for code at the top
// where it stands. What a module that is not here may have is no proof of ours.
#include "edge_cases.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

const std::string kRun = "def run():\n    return 1\n\n\n";
const std::string kGo = "\n\ndef go():\n    run()\n";

/// Two statements of a module, and whose `run` Python calls between them and once both have run:
/// "own", the module's, "impl" and "whole", of the files here, or "lib", which is not here; with a
/// `|` where that depends on what the library has.
struct Statements {
    std::string_view above;
    std::string_view below;
    std::string_view between;
    std::string_view loaded;
};

void PrintTo(const Statements& s, std::ostream* out) {
    *out << s.above << ", " << s.below;
}

class PythonBound : public ::testing::TestWithParam<Statements> {};

const std::map<std::string_view, std::string> kStatements{
    {"", ""},
    {"def", kRun},
    {"import", "from pkg.impl import run\n"},
    {"import unseen", "from lib import run\n"},
    {"star", "from pkg.whole import *\n"},
    {"star without", "from pkg.bare import *\n"},
    {"star unseen", "from lib import *\n"},
};

const std::map<std::string_view, std::string> kHomes{
    {"own", "both.py"}, {"impl", "pkg/impl.py"}, {"whole", "pkg/whole.py"}};

/// The calls of `from` that `edges` lead to a `run`, as Statements says it; with a `?` where they
/// are no proof.
std::string calls(const std::vector<std::string>& edges, const std::string& from) {
    std::string out;
    for (const auto& [name, file] : kHomes) {
        for (const auto& edge : edges) {
            if (edge.starts_with(from + " -calls") && edge.ends_with("-> " + file + ":run")) {
                const bool proven = edge.starts_with(from + " -calls[resolved]");
                out += (out.empty() ? "" : "|") + std::string(name) + (proven ? "" : "?");
            }
        }
    }
    return out;
}

/// What of `python` can be said: one that is here for certain, else those that are, each a guess.
std::string known(std::string_view python) {
    std::string out;
    const bool one = python.find('|') == std::string_view::npos;
    for (const auto& [name, _] : kHomes) {
        if (python.find(name) != std::string_view::npos) {
            out += (out.empty() ? "" : "|") + std::string(name) + (one ? "" : "?");
        }
    }
    return out;
}

TEST_P(PythonBound, IsWhatTheLastStatementGives) {
    const auto& [above, below, between, loaded] = GetParam();
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"pkg/__init__.py", ""},
                   {"pkg/impl.py", kRun},
                   {"pkg/whole.py", kRun},
                   {"pkg/bare.py", "LIMIT = 3\n"},
                   {"both.py", kStatements.at(above) + "run()\n" + kStatements.at(below) + kGo},
                   {"use.py", "from both import run\n" + kGo}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(calls(edges, "both.py"), known(between)) << "between them";
    EXPECT_EQ(calls(edges, "both.py:go"), known(loaded)) << "in a function";
    EXPECT_EQ(calls(edges, "use.py:go"), known(loaded)) << "in another file";
}

// As Python ran them, with a library that has a `run` and with one that has none.
INSTANTIATE_TEST_SUITE_P(
    OfTwoStatements, PythonBound,
    ::testing::Values(
        Statements{"def", "", "own", "own"}, Statements{"def", "import", "own", "impl"},
        Statements{"def", "import unseen", "own", "lib"}, Statements{"def", "star", "own", "whole"},
        Statements{"def", "star without", "own", "own"},
        Statements{"def", "star unseen", "own", "own|lib"},

        Statements{"import", "", "impl", "impl"}, Statements{"import", "def", "impl", "own"},
        Statements{"import", "import unseen", "impl", "lib"},
        Statements{"import", "star", "impl", "whole"},
        Statements{"import", "star without", "impl", "impl"},
        Statements{"import", "star unseen", "impl", "impl|lib"},

        Statements{"import unseen", "", "lib", "lib"},
        Statements{"import unseen", "def", "lib", "own"},
        Statements{"import unseen", "import", "lib", "impl"},
        Statements{"import unseen", "star", "lib", "whole"},
        Statements{"import unseen", "star without", "lib", "lib"},
        Statements{"import unseen", "star unseen", "lib", "lib"},

        Statements{"star", "", "whole", "whole"}, Statements{"star", "def", "whole", "own"},
        Statements{"star", "import", "whole", "impl"},
        Statements{"star", "import unseen", "whole", "lib"},
        Statements{"star", "star without", "whole", "whole"},
        Statements{"star", "star unseen", "whole", "whole|lib"},

        Statements{"star without", "def", "", "own"},
        Statements{"star without", "import", "", "impl"},
        Statements{"star without", "import unseen", "", "lib"},
        Statements{"star without", "star", "", "whole"},
        Statements{"star without", "star unseen", "", "lib"},

        Statements{"star unseen", "", "lib", "lib"}, Statements{"star unseen", "def", "lib", "own"},
        Statements{"star unseen", "import", "lib", "impl"},
        Statements{"star unseen", "import unseen", "lib", "lib"},
        Statements{"star unseen", "star", "lib", "whole"},
        Statements{"star unseen", "star without", "lib", "lib"}));

class PythonNames : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonNames, AreWhatTheLastStatementGives) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kOwn = "pkg/__init__.py";

/// `go` runs the `run` of a package whose `__init__.py` is `text`; `to`, the file that has one.
EdgeCase package(const char* what, const std::string& text, const std::string& expected,
                 const std::string& to = "pkg/impl.py") {
    return {what,
            {{"pkg/__init__.py", text},
             {"pkg/impl.py", kRun},
             {"pkg/bare.py", "LIMIT = 3\n"},
             {"pkg/thin.py", "from lib import *\n"},
             {"pkg/given.py", "from lib import run\n"},
             {"pkg/run.py", kRun},
             {"pkg/named.py", "__all__ = [\"LIMIT\"]\nLIMIT = 3\n\n\n" + kRun},
             {"pkg/told.py", "__all__ = [\"LIMIT\"]\n__all__ += more()\nLIMIT = 3\n\n\n" + kRun},
             {"use.py", "from pkg import run\n" + kGo}},
            "use.py:go",
            to + ":run",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfAPackage, PythonNames,
    ::testing::Values(
        package("a star that hands on a library", kRun + "from .thin import *\n", "candidate",
                kOwn),
        package("a star that has a library's", "from .impl import *\nfrom .given import *\n",
                "none"),
        package("an import, below it a star that has a library's",
                "from .impl import run\nfrom .given import *\n", "none"),
        package("a star that has a library's, below it ours",
                "from .given import *\nfrom .impl import *\n", "certain"),
        package("a star of a file that is not here", kRun + "from .gone import *\n", "candidate",
                kOwn),
        package("a star that says what it brings", kRun + "from .named import *\n", "certain",
                kOwn),
        package("a star that does not tell what it brings", kRun + "from .told import *\n",
                "candidate", kOwn),
        package("a definition that may not run",
                "from lib import *\n\nif LIMIT:\n    def run():\n        return 1\n", "candidate",
                kOwn),
        package("an import that may fail, or else a definition",
                "try:\n    from lib import run\nexcept ImportError:\n    def run():\n"
                "        return 1\n",
                "candidate", kOwn),
        package("a library's star, or else ours",
                "try:\n    from lib import *\nexcept ImportError:\n    from .impl import *\n",
                "candidate"),
        package("an import in a function, for all",
                kRun + "def put():\n    global run\n"
                       "    from lib import run\n",
                "candidate", kOwn),
        package("a module that is called so", kRun + "import lib as run\n", "none", kOwn),
        package("a value that it may be given",
                "from .impl import run\n\ntry:\n    import quick\n\n    run = quick.run\n"
                "except ImportError:\n    pass\n",
                "candidate"),
        package("one of several values", "from .impl import run\n\nrun, LIMIT = both()\n",
                "candidate"),
        package("no value yet",
                "from .impl import run\n\ntry:\n    LIMIT = 1\nexcept KeyError:\n"
                "    run = None\n",
                "certain"),
        package("a type and no value", "from .impl import *\n\nrun: object\n", "certain"),
        package("a function of a file of its name", "from .run import run\n", "certain",
                "pkg/run.py"),
        package("what a loop leaves of it",
                "from .impl import run\n\nfor run in every():\n"
                "    pass\n",
                "candidate")));

/// The same where the file itself has the statements: `text`, and `go` below them.
EdgeCase file(const char* what, const std::string& text, const std::string& to,
              const std::string& expected, const std::string& from = "use.py:go") {
    return {what,
            {{"pkg/__init__.py", ""},
             {"pkg/impl.py", kRun},
             {"pkg/whole.py", kRun},
             {"use.py", from == "use.py" ? text : text + kGo}},
            from,
            to + ":run",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfTheFile, PythonNames,
    ::testing::Values(
        file("what a function imports is its own",
             "from lib import *\n\n\ndef call():\n    from pkg.impl import run\n\n    run()\n",
             "pkg/impl.py", "certain", "use.py:call"),
        // A settings file ends in `from .local import *`, and was read by then.
        file("a use at the top, above the star", kRun + "run()\n\nfrom lib import *\n", "use.py",
             "certain", "use.py"),
        file("a use between a star and one more definition",
             kRun + "from lib import *\n\nrun()\n\n\n" + kRun, "use.py", "candidate", "use.py"),
        file("a use between two stars",
             "from pkg.impl import *\n\nrun()\n\nfrom pkg.whole import *\n", "pkg/impl.py",
             "certain", "use.py"),
        file("is none of the star below it",
             "from pkg.impl import *\n\nrun()\n\nfrom pkg.whole import *\n", "pkg/whole.py", "none",
             "use.py"),
        file("a class's body runs where it stands",
             "from pkg.impl import run\n\n\nclass Till:\n    run()\n\n\nfrom lib import run\n",
             "pkg/impl.py", "certain", "use.py:Till"),
        file("and so does what a function starts with",
             "from pkg.impl import run\n\n\ndef call(got=run()):\n    return got\n\n\n"
             "from lib import run\n",
             "pkg/impl.py", "certain", "use.py:call")));

const std::string kTill =
    "class Till:\n    def open(self):\n        return 1\n\n    @staticmethod\n"
    "    def make():\n        return 1\n\n\n";

/// `go`, which has `text` in it, opens the Till of `to`; `head` is what stands above it.
EdgeCase opens(const char* what, const std::string& head, const std::string& text,
               const std::string& expected, const std::string& to = "use.py:Till.open") {
    return {what,
            {{"kit/__init__.py", ""},
             {"kit/tills.py", kTill},
             {"kit/tools.py", "def open():\n    return 1\n"},
             {"use.py", head + "\n\n" + text}},
            text.starts_with("class") ? "use.py:Child.go" : "use.py:go",
            to,
            expected};
}

const std::string kUse = "def go():\n    Till().open()\n";
const std::string kTyped = "def go(till: Till):\n    till.open()\n";
const std::string kChild = "class Child(Till):\n    def go(self):\n        self.open()\n";
const std::string kThere = "kit/tills.py:Till.open";

// What a class or a module is called is a name as any other.
INSTANTIATE_TEST_SUITE_P(
    OfAMember, PythonNames,
    ::testing::Values(
        opens("a class, below it a library's star", kTill + "from lib import *\n", kUse,
              "candidate"),
        opens("its static method", kTill + "from lib import *\n", "def go():\n    Till.make()\n",
              "candidate", "use.py:Till.make"),
        opens("a parameter of the type", kTill + "from lib import *\n", kTyped, "candidate"),
        opens("which is the one imported below", kTill + "from kit.tills import Till\n", kTyped,
              "certain", kThere),
        opens("and not the file's", kTill + "from kit.tills import Till\n", kTyped, "none"),
        opens("a base that a library's hides", kTill + "from lib import Till\n", kChild,
              "candidate"),
        opens("a base that is bound again below",
              kTill + "class Child(Till):\n    def go(self):\n        self.open()\n\n\n",
              "def go():\n    Child().open()\n\n\nfrom lib import Till\n", "certain"),
        opens("an imported class", "from kit.tills import Till\nfrom lib import *\n", kUse,
              "candidate", kThere),
        opens("an imported module", "from kit import tools\nfrom lib import *\n",
              "def go():\n    tools.open()\n", "candidate", "kit/tools.py:open"),
        opens("the star above it", "from lib import *\nfrom kit import tools\n",
              "def go():\n    tools.open()\n", "certain", "kit/tools.py:open"),
        opens("a module that is imported as one", "import kit.tools as tools\nfrom lib import *\n",
              "def go():\n    tools.open()\n", "candidate", "kit/tools.py:open")));

/// `from pkg import tools`, where `pkg/tools.py` is, and `init` is what the package says itself.
EdgeCase beside(const char* what, const std::string& init, const std::string& expected) {
    return {what,
            {{"pkg/__init__.py", init},
             {"pkg/tools.py", "def open():\n    return 1\n"},
             {"use.py", "from pkg import tools\n\n\ndef go():\n    tools.open()\n"}},
            "use.py:go",
            "pkg/tools.py:open",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfAFileOfAPackage, PythonNames,
    ::testing::Values(beside("the package has nothing by its name", "", "certain"),
                      beside("the package imports it", "from . import tools\n", "certain"),
                      beside("a library's star may", "from lib import *\n", "candidate"),
                      // Who imports `pkg.tools` before that makes the file the package's `tools`.
                      beside("it has a library's", "from lib import tools\n", "candidate"),
                      beside("it may have a library's",
                             "try:\n    from lib import tools\nexcept ImportError:\n    pass\n",
                             "candidate"),
                      beside("it runs the file, and has a library's below",
                             "from .tools import open\nfrom lib import tools\n", "none")));

const std::string kTools = "def open():\n    return 1\n";
const std::string kOpen = "\n\ndef go():\n    tools.open()\n";
const std::string kShop = "\n\ndef go():\n    models.Till()\n";

/// Each of these Python was asked for (`bin/qa python-names` asks for thousands more).
INSTANTIATE_TEST_SUITE_P(
    BetweenModules, PythonNames,
    ::testing::Values(
        EdgeCase{"a package says what `models` is, and no other name taken with it does",
                 {{"shop/__init__.py", ""},
                  {"shop/models.py", kTill},
                  {"shop/views.py", "from accounts import models\n"},
                  {"accounts/__init__.py", ""},
                  {"accounts/models.py", kTill},
                  {"use.py", "from shop import models, views\n" + kShop}},
                 "use.py:go",
                 "shop/models.py:Till",
                 "certain"},
        EdgeCase{"nor what that one calls so",
                 {{"shop/__init__.py", ""},
                  {"shop/models.py", kTill},
                  {"shop/views.py", "from accounts import models\n"},
                  {"accounts/__init__.py", ""},
                  {"accounts/models.py", kTill},
                  {"use.py", "from shop import models, views\n" + kShop}},
                 "use.py:go",
                 "accounts/models.py:Till",
                 "none"},
        EdgeCase{"two modules that import each other",
                 {{"app/__init__.py", kRun + "from .views import *\n"},
                  {"app/views.py", "from app import run\n"},
                  {"use.py", "from app import run\n" + kGo}},
                 "use.py:go",
                 "app/__init__.py:run",
                 "certain"},
        EdgeCase{"a star of a module that takes the name back from here",
                 {{"pkg/__init__.py", "from .a import *\nfrom .b import *\n"},
                  {"pkg/a.py", kRun},
                  {"pkg/b.py", "from . import run\n"},
                  {"use.py", "from pkg import run\n" + kGo}},
                 "use.py:go",
                 "pkg/a.py:run",
                 "certain"},
        // `b` is read half way through `a`, and takes x's.
        EdgeCase{"a cycle of stars, and what is read first",
                 {{"a.py", "from x import *\nfrom b import *\n"},
                  {"b.py", kRun + "from a import *\n"},
                  {"x.py", kRun},
                  {"use.py", "from a import run\n" + kGo}},
                 "use.py:go",
                 "b.py:run",
                 "candidate"},
        EdgeCase{"a star of a package that calls a file so once this one is read",
                 {{"pkg/__init__.py", kRun + "from pkg.run import run as go\n"},
                  {"pkg/run.py", "from . import *\n\nrun()\n"}},
                 "pkg/run.py",
                 "pkg/__init__.py:run",
                 "certain"},
        EdgeCase{"a module that is read before the package is bound to its last",
                 {{"app/__init__.py", "from lib import run\nfrom .views import go\n\n\n" + kRun},
                  {"app/views.py", "from app import run\n" + kGo}},
                 "app/views.py:go",
                 "app/__init__.py:run",
                 "candidate"},
        EdgeCase{"nor is what the module itself has of it at the top",
                 {{"app/__init__.py", "from lib import run\nfrom .views import go\n\n\n" + kRun},
                  {"app/views.py", "import app\n\napp.run()\n" + kGo}},
                 "app/views.py",
                 "app/__init__.py:run",
                 "candidate"},
        EdgeCase{"where a function asks once all is read",
                 {{"app/__init__.py", "from lib import run\nfrom .views import go\n\n\n" + kRun},
                  {"app/views.py", "import app\n\n\ndef go():\n    app.run()\n"}},
                 "app/views.py:go",
                 "app/__init__.py:run",
                 "certain"},
        EdgeCase{"a class that is called as its file, by the whole name of that",
                 {{"shop/__init__.py", "from .tills import tills\n"},
                  {"shop/tills.py", "class tills:\n    @staticmethod\n    def open():\n"
                                    "        return 1\n\n\ndef open():\n    return 1\n"},
                  {"use.py", "import shop.tills\n\n\ndef go():\n    shop.tills.open()\n"}},
                 "use.py:go",
                 "shop/tills.py:tills.open",
                 "certain"},
        EdgeCase{"a file by its whole name",
                 {{"shop/__init__.py", ""},
                  {"shop/tills.py", kRun},
                  {"use.py", "import shop.tills\n\nshop.tills.run()\n"}},
                 "use.py",
                 "shop/tills.py:run",
                 "certain"},
        EdgeCase{"a star brings a file that `__all__` names",
                 {{"kit/__init__.py", ""},
                  {"kit/tools.py", kTools},
                  {"pkg/__init__.py", "__all__ = [\"tools\"]\n"},
                  {"pkg/tools.py", kTools},
                  {"use.py", "from kit import tools\nfrom pkg import *\n" + kOpen}},
                 "use.py:go",
                 "pkg/tools.py:open",
                 "certain"},
        EdgeCase{"and one that the package imports from",
                 {{"kit/__init__.py", ""},
                  {"kit/tools.py", kTools},
                  {"pkg/__init__.py", "from .tools import helper\n"},
                  {"pkg/tools.py", kTools + "\n\ndef helper():\n    return 1\n"},
                  {"use.py", "from kit import tools\nfrom pkg import *\n" + kOpen}},
                 "use.py:go",
                 "pkg/tools.py:open",
                 "certain"},
        EdgeCase{"and may bring one that anybody imports",
                 {{"kit/__init__.py", ""},
                  {"kit/tools.py", kTools},
                  {"pkg/__init__.py", ""},
                  {"pkg/tools.py", kTools},
                  {"use.py", "from kit import tools\nfrom pkg import *\n" + kOpen}},
                 "use.py:go",
                 "kit/tools.py:open",
                 "candidate"},
        EdgeCase{"`import tools.tills` binds `tools`",
                 {{"kit/__init__.py", ""},
                  {"kit/tools.py", kTools},
                  {"tools/__init__.py", kTools},
                  {"tools/tills.py", kTill},
                  {"use.py", "from kit import tools\nimport tools.tills\n" + kOpen}},
                 "use.py:go",
                 "tools/__init__.py:open",
                 "certain"},
        EdgeCase{
            "a class of the file below an imported one",
            {{"kit.py", kTill},
             {"use.py", "from kit import Till\n\n\n" + kTill + "def go():\n    Till.make()\n"}},
            "use.py:go",
            "use.py:Till.make",
            "certain"},
        EdgeCase{
            "which hides that one",
            {{"kit.py", kTill},
             {"use.py", "from kit import Till\n\n\n" + kTill + "def go():\n    Till.make()\n"}},
            "use.py:go",
            "kit.py:Till.make",
            "none"},
        EdgeCase{
            "a parameter is none of the module",
            {{"kit.py", kTill},
             {"use.py", "from kit import Till\n\n\n" + kTill + "def go(Till):\n    Till.make()\n"}},
            "use.py:go",
            "use.py:Till.make",
            "candidate"}));

const std::string kSquare = "class Square:\n    def unit(self) -> Square:\n        return self\n\n"
                            "    def parse(self, text: \"Square\"):\n        return text\n";

/// A base is looked up where it stands; the rest: resolve_python_annotations_test.cpp.
INSTANTIATE_TEST_SUITE_P(
    OfAnAnnotation, PythonNames,
    ::testing::Values(
        EdgeCase{"its own class",
                 {{"use.py", kSquare}},
                 "use.py:Square.unit",
                 "use.py:Square",
                 "certain"},
        EdgeCase{
            "in quotes", {{"use.py", kSquare}}, "use.py:Square.parse", "use.py:Square", "certain"},
        EdgeCase{"its own class, called as an imported one",
                 {{"kit.py", kSquare}, {"use.py", "from kit import Square\n\n\n" + kSquare}},
                 "use.py:Square.unit",
                 "use.py:Square",
                 "candidate"},
        EdgeCase{
            "a class further down",
            {{"kit.py", kTill},
             {"use.py",
              "from kit import Till\n\n\ndef line(till: Till):\n    return till\n\n\n" + kTill}},
            "use.py:line",
            "use.py:Till",
            "candidate"},
        EdgeCase{
            "a base is the one above",
            {{"kit.py", kTill},
             {"use.py", "from kit import Till\n\n\nclass Child(Till):\n    pass\n\n\n" + kTill}},
            "use.py:Child",
            "kit.py:Till",
            "certain"}));

} // namespace
