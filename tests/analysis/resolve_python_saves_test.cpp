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
        test::Kept kept;
        if (start == test::Start::restored) {
            kept = test::kept_of(*graph, files);
            graph = test::restored(*graph, files, extracted);
        }
        const auto save = [&](const std::string& text) {
            files["pkg/__init__.py"] = text;
            test::feed(*graph, "pkg/__init__.py", text, extracted);
            for (const auto file : graph->settle()) {
                kept.erase(std::string(graph->resolver().path(file)));
            }
            return test::differs(*graph, files, kept, extracted);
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
        test::Save{"a module is moved away",
                   {{"app/__init__.py", "LIMIT = 3\n"},
                    {"app/till.py", kRun},
                    {"use.py", "from app.till import run\n" + kGo}},
                   {{"app/desk.py", kRun}, {"app/till.py", ""}}},
        test::Save{"and comes back",
                   {{"app/__init__.py", "LIMIT = 3\n"},
                    {"app/desk.py", kRun},
                    {"use.py", "from app.till import run\n" + kGo}},
                   {{"app/till.py", kRun}}},
        test::Save{"an import that is read further down",
                   {{"app/__init__.py", "import views\nfrom lib import run\n\n\n" + kRun},
                    {"views.py", "from app import run\n" + kGo}},
                   {{"app/__init__.py", "from lib import run\nimport views\n\n\n" + kRun}}}));

// Whether a folder is a root of sys.path (resolve/imports_python.cpp).
INSTANTIATE_TEST_SUITE_P(
    OfARoot, PythonSave,
    testing::Values(
        test::Save{"the folder is a package from now on",
                   {{"shop/tools.py", kTools}, {"shop/use.py", "import tools\n" + kOpen}},
                   {{"shop/__init__.py", "LIMIT = 3\n"}}},
        test::Save{"and is none any more",
                   {{"shop/__init__.py", "LIMIT = 3\n"},
                    {"shop/tools.py", kTools},
                    {"shop/use.py", "import tools\n" + kOpen}},
                   {{"shop/__init__.py", ""}}},
        test::Save{"a file that is called like the library, which waits for the package too then",
                   {{"shop/__init__.py", "LIMIT = 3\n"},
                    {"shop/use.py", "import tools\nfrom shop import LIMIT\n" + kOpen}},
                   {{"shop/tools.py", kTools}},
                   test::Save::Changes::waits},
        test::Save{"a file speaks of its package from now on",
                   {{"shop/__init__.py", "LIMIT = 3\n"},
                    {"shop/tools.py", kTools},
                    {"shop/hub.py", "import tools\n"},
                    {"use.py", "from shop.hub import tools\n" + kOpen}},
                   {{"shop/hub.py", "import tools\nfrom . import LIMIT\n"}}},
        test::Save{"and does not any more",
                   {{"shop/__init__.py", "LIMIT = 3\n"},
                    {"shop/tools.py", kTools},
                    {"shop/hub.py", "import tools\nfrom . import LIMIT\n"},
                    {"use.py", "from shop.hub import tools\n" + kOpen}},
                   {{"shop/hub.py", "import tools\n"}}},
        test::Save{
            "another root has the module too",
            {{"src/tests/shop.py", kRun}, {"src/tests/use.py", "from shop import run\n" + kGo}},
            {{"src/shop.py", kRun}}},
        test::Save{"and does not any more",
                   {{"src/tests/shop.py", kRun},
                    {"src/shop.py", kRun},
                    {"src/tests/use.py", "from shop import run\n" + kGo}},
                   {{"src/tests/shop.py", ""}}},
        test::Save{"src has the module of the root too",
                   {{"shop.py", kRun}, {"src/app/use.py", "from shop import run\n" + kGo}},
                   {{"src/shop.py", kRun}}},
        test::Save{"a file comes that Python takes before the folder",
                   {{"shop/till.py", kRun}, {"use.py", "from shop.till import run\n" + kGo}},
                   {{"shop.py", "LIMIT = 3\n"}}},
        test::Save{"the root gets a package of the name that src has",
                   {{"src/shop/till.py", kRun}, {"use.py", "from shop.till import run\n" + kGo}},
                   {{"shop/__init__.py", "LIMIT = 3\n"}}},
        test::Save{"and the folder is a package from now on",
                   {{"shop.py", "LIMIT = 3\n"},
                    {"shop/till.py", kRun},
                    {"use.py", "from shop.till import run\n" + kGo}},
                   {{"shop/__init__.py", "LIMIT = 3\n"}}}));

const std::string kTill = "class Till:\n    def open(self):\n        return 1\n\n\n";
const std::string kGive = "def give() -> Till:\n    return KEPT[0]\n\n\n";
const std::string kFromKit = "from kit import Till\n\n\n";
/// Another file is not told which of two annotations it is that stands between the two: that of
/// `give` is a guess beside this one (PythonUses::of_either_type).
const std::string kNames = "class Low:\n    def put(self, till: Till):\n        return till\n\n\n";

/// far.py calls what `give` of use.py gives, whose text is `before` and then `after`.
test::Save moved(const char* what, const std::string& before, const std::string& after) {
    return {what,
            {{"kit.py", kTill},
             {"use.py", before},
             {"far.py", "from use import give\n\n\ndef go():\n    give().open()\n"}},
            {{"use.py", after}}};
}

// An annotation is read where it stands, or once the module is there (extract::kReadBetween).
INSTANTIATE_TEST_SUITE_P(
    OfATypeBoundTwice, PythonSave,
    testing::Values(
        moved("a function is moved between the two", kFromKit + kTill + kGive,
              kFromKit + kGive + kTill),
        moved("and from there", kFromKit + kGive + kTill, kFromKit + kTill + kGive),
        moved("the file says which it is", kFromKit + kGive + kTill,
              "from __future__ import annotations\n" + kFromKit + kGive + kTill),
        moved("a class that names one comes between", kFromKit + kTill + kGive,
              kFromKit + kNames + kTill + kGive),
        moved("a class that names none comes between", kFromKit + kNames + kTill + kGive,
              kFromKit + "class Low:\n    pass\n\n\n" + kTill + kGive),
        test::Save{"a function is moved between two stars",
                   {{"kit.py", kTill},
                    {"kat.py", kTill},
                    {"use.py", "from kit import *\nfrom kat import *\n\n\n" + kGive},
                    {"far.py", "from use import give\n\n\ndef go():\n    give().open()\n"}},
                   {{"use.py", "from kit import *\n\n\n" + kGive + "from kat import *\n"}}},
        test::Save{"a star above it has one from now on",
                   {{"kit.py", "LIMIT = 3\n"},
                    {"use.py", "from kit import *\n\n\n" + kGive + kTill},
                    {"far.py", "from use import give\n\n\ndef go():\n    give().open()\n"}},
                   {{"kit.py", kTill}}}));

const std::string kLibraryStar = "from lib import *\n\n\n";
const std::string kLow = "class Low(Till):\n    pass\n\n\n";
const std::string kKept = "it = Till()\n\n\n";

/// far.py calls `open` of what `said` gives, which use.py has `by` a name, and use.py is `before`
/// and then `after`.
test::Save above(const char* what, const std::string& by, const std::string& said,
                 const std::string& before, const std::string& after) {
    return {what,
            {{"kit.py", kTill},
             {"use.py", before},
             {"far.py", "from use import " + by + "\n\n\ndef go():\n    " + said + ".open()\n"}},
            {{"use.py", after}}};
}

// Who asks for a class of use.py asks for its base as it is where the class stands, and for what a
// value is made of where that is made: by the statements above it, and not by the last alone.
INSTANTIATE_TEST_SUITE_P(
    OfWhatStandsAboveTheLast, PythonSave,
    testing::Values(above("a class is moved above the last of its base's name", "Low", "Low()",
                          kFromKit + kTill + kLow, kFromKit + kLow + kTill),
                    above("and below it", "Low", "Low()", kFromKit + kLow + kTill,
                          kFromKit + kTill + kLow),
                    above("a class is moved above it, below a library's star", "Low", "Low()",
                          kLibraryStar + kTill + kLow, kLibraryStar + kLow + kTill),
                    above("a value is made above it", "it", "it", kFromKit + kTill + kKept,
                          kFromKit + kKept + kTill),
                    above("and below it once more", "it", "it", kFromKit + kKept + kTill,
                          kFromKit + kTill + kKept)));

// One statement has the name, and a star that comes above it says something to who reads that far.
INSTANTIATE_TEST_SUITE_P(
    OfAStarAboveTheOneStatement, PythonSave,
    testing::Values(
        above("a library's star comes above a base", "Low", "Low()", kLow + kTill,
              kLibraryStar + kLow + kTill),
        above("and goes", "Low", "Low()", kLibraryStar + kLow + kTill, kLow + kTill),
        above("it comes above the type of a function", "give", "give()", kGive + kTill,
              kLibraryStar + kGive + kTill),
        above("and goes from there", "give", "give()", kLibraryStar + kGive + kTill, kGive + kTill),
        test::Save{"it comes above an import that leads back",
                   {{"a.py", "import b\n\n\n" + kRun}, {"b.py", "from a import run\n" + kGo}},
                   {{"a.py", "from lib import *\nimport b\n\n\n" + kRun}}},
        test::Save{"a star that has the name comes above such an import",
                   {{"a.py", "import b\n\n\n" + kRun},
                    {"b.py", "from a import run\n" + kGo},
                    {"c.py", kRun}},
                   {{"a.py", "from c import *\nimport b\n\n\n" + kRun}}}));

const std::string kBox = "\n    class Box(Till):\n        pass\n\n";
/// It runs once the module is read, and finds what stands below it too.
const std::string kMake = "\n    def Box():\n        return Till()\n\n";
const std::string kNewTill = "    from a import Till\n";
const std::string kOldTill = "    from b import Till\n";

/// far.py calls what the `Box` of use.py has, whose text is `before` and then `after`.
test::Save in_an_arm(const char* what, const std::string& before, const std::string& after) {
    return {what,
            {{"a.py", kTill},
             {"b.py", kTill},
             {"use.py", before},
             {"far.py", "from use import Box\n\n\ndef go():\n    Box().open()\n"}},
            {{"use.py", after}}};
}

// A class in an arm of an `if` has the base that this arm binds (extract::PythonArms).
INSTANTIATE_TEST_SUITE_P(
    OfAnArm, PythonSave,
    testing::Values(in_an_arm("a class is moved to the other arm",
                              "if NEW:\n" + kNewTill + kBox + "else:\n" + kOldTill,
                              "if NEW:\n" + kNewTill + "else:\n" + kOldTill + kBox),
                    in_an_arm("the other arm becomes an `if` of its own",
                              "if NEW:\n" + kNewTill + kMake + "else:\n" + kOldTill,
                              "if NEW:\n" + kNewTill + kMake + "if OLD:\n" + kOldTill),
                    in_an_arm("the other arm takes its import further in",
                              "if NEW:\n" + kNewTill + kMake + "if OLD:\n" + kOldTill,
                              "if NEW:\n" + kNewTill + kMake + "else:\n    if OLD:\n    " +
                                  kOldTill),
                    in_an_arm("a class is moved to where the `try` is at its end",
                              kOldTill.substr(4) + "try:\n" + kNewTill + "except ImportError:\n" +
                                  kBox + "else:\n    LIMIT = 3\n",
                              kOldTill.substr(4) + "try:\n" + kNewTill +
                                  "except ImportError:\n    pass\nelse:\n" + kBox),
                    in_an_arm("a class is taken out of it",
                              "if NEW:\n" + kNewTill + kBox + "else:\n" + kOldTill,
                              "if NEW:\n" + kNewTill + "else:\n" + kOldTill +
                                  "\n\nclass Box(Till):\n    pass\n")));

const std::string kKeep = "from kit import Till\n\n\nclass Keep:\n    kind = Till\n\n"
                          "    def __init__(self):\n        self.till = self.kind()\n\n"
                          "    def go(self):\n        self.till.open()\n";
const std::string kFake = "from keep import Keep\nfrom kit import Fake\n\n\n";

/// far.py reads what an object of `Tall`, a class below the `Keep` of keep.py, was given; `path` is
/// `before` and then `after`.
test::Save given(const char* what, const std::string& path, const std::string& before,
                 const std::string& after) {
    test::Project files{{"kit.py", kTill + "class Fake:\n    def open(self):\n        return 2\n"},
                        {"keep.py", kKeep},
                        {"mid.py", kFake + "class Mid(Keep):\n    pass\n"},
                        {"make.py", kFake + "def make():\n    return Fake()\n"},
                        {"far.py", "from mid import Mid\n\n\nclass Tall(Mid):\n"
                                   "    def went(self):\n        self.till.open()\n"}};
    files[path] = before;
    return {what, files, {{path, after}}};
}

const std::string kPut =
    "from make import make\n\n\ndef put(x):\n    it = make()\n    it.till = x\n";

// What a method gives its object, and who else writes it (resolve/written_elsewhere.cpp).
INSTANTIATE_TEST_SUITE_P(
    OfWhatAnObjectIsGiven, PythonSave,
    testing::Values(
        given("a class between gives it another", "mid.py", kFake + "class Mid(Keep):\n    pass\n",
              kFake + "class Mid(Keep):\n    def fill(self):\n        self.till = Fake()\n"),
        given("a class between holds another class", "mid.py",
              kFake + "class Mid(Keep):\n    pass\n",
              kFake + "class Mid(Keep):\n    kind = Fake\n"),
        given("a class below gives it another", "low.py", "LIMIT = 3\n",
              "from far import Tall\nfrom kit import Fake\n\n\nclass Low(Tall):\n"
              "    def fill(self):\n        self.till = Fake()\n"),
        given("somebody writes it on a Keep", "put.py", "def put(keep, x):\n    keep.till = x\n",
              kFake + "def put(keep: Keep, x):\n    keep.till = x\n"),
        given("a stranger's object gets one", "put.py", "LIMIT = 3\n",
              "def put(keep, x):\n    keep.till = x\n"),
        given("and none any more", "put.py", "def put(keep, x):\n    keep.till = x\n",
              "LIMIT = 3\n"),
        given("the class holds another one", "keep.py", kKeep,
              "from kit import Fake as Till\n" + kKeep.substr(kKeep.find('\n') + 1)),
        given("its body gives it one, which any write may change", "keep.py",
              kKeep + "\n\ndef put(far, x):\n    return far\n",
              kKeep + "\n\ndef put(far, x):\n    far.till = x\n")));

TEST(PythonSaves, WhatAFunctionGivesThatIsWrittenOn) {
    test::Save save = given("the function makes a Tall from now on", "make.py",
                            kFake + "def make():\n"
                                    "    return Fake()\n",
                            "from far import Tall\n\n\ndef make():\n    return Tall()\n");
    save.before["put.py"] = kPut;
    for (const auto start : {test::Start::extracted, test::Start::restored}) {
        test::leaves_what_a_fresh_graph_says(save, start);
    }
}

// Who guesses at `self.side` asks each class that has a `side` for its base, by the names that are
// there where the class stands. An import that is moved past it changes no answer yet, but who
// asked waits for where the import leads from then on: here to the file itself.
TEST(PythonOrder, IsAskedForAgain) {
    const std::string box = "class Box(lib.Base):\n    def __init__(self, side):\n"
                            "        self.side = side\n";
    const std::string import = "import lib\n";
    for (const auto& [before, after] :
         {std::pair(box + import, import + box), std::pair(import + box, box + import)}) {
        test::Project files{{"p/lib.py", before}, {"p/cube.py", "return self.side\n"}};
        test::ExtractedFiles extracted;
        graph::CodeGraph graph(parse::LanguageRegistry::builtin());
        test::load(graph, files, extracted);
        files["p/lib.py"] = after;
        test::feed(graph, "p/lib.py", after, extracted);
        (void)graph.settle();
        EXPECT_EQ(test::differs(graph, files, {}, extracted), "") << after;
    }
}

} // namespace
