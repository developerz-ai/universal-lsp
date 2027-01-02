// What a name in an annotation means where the module binds it above and below: Python 3.13 and
// those before look it up where it stands, from 3.14 on it is once somebody asks for it. Each row
// was asked of 3.12 and 3.15; where these say the same, so does the edge, for certain.
#include "edge_cases.hpp"

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonAnnotations : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonAnnotations, MeanWhatEachPythonSays) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kTill = "class Till:\n    pass\n\n\n";

/// What `line` of use.py names, that imports the Till of kit.py, has `text`, and then a Till.
EdgeCase between(const char* what, const std::string& text, const std::string& to,
                 const std::string& expected, const std::string& above = "") {
    return {what,
            {{"kit.py", kTill},
             {"use.py", above + "from kit import Till\n\n\n" + text + "\n\n" + kTill}},
            "use.py:line",
            to + ":Till",
            expected};
}

const std::string kPlain = "def line(till: Till):\n    return 1\n";
const std::string kUnion = "def line(till: Till | None):\n    return 1\n";
const std::string kFuture = "from __future__ import annotations\n\n";

INSTANTIATE_TEST_SUITE_P(
    BetweenTwo, PythonAnnotations,
    ::testing::Values(
        between("of a parameter, the one above", kPlain, "kit.py", "candidate"),
        between("of a parameter, the one below", kPlain, "use.py", "candidate"),
        between("of a union, the one above", kUnion, "kit.py", "candidate"),
        between("of a union, the one below", kUnion, "use.py", "candidate"),
        between("of what it returns", "def line() -> list[Till]:\n    return []\n", "kit.py",
                "candidate"),
        between("of an optional by its module",
                "def line(till: typing.Optional[Till]):\n    return 1\n", "kit.py", "candidate"),
        between("of a callable's list",
                "def line(till: typing.Callable[[int, Till], None]):\n    return 1\n", "kit.py",
                "candidate"),
        between("of what it returns, or None", "def line() -> None | Till:\n    return None\n",
                "kit.py", "candidate"),
        between("of a part of it", "def line(till: Till.Kind):\n    return 1\n", "kit.py",
                "candidate"),
        between("in parentheses", "def line(till: (Till | None)):\n    return 1\n", "kit.py",
                "candidate"),
        between("in quotes it is read late", "def line(till: \"Till\"):\n    return 1\n", "use.py",
                "certain"),
        between("and with the import that says so", kPlain, "use.py", "certain", kFuture),
        between("a union as well", kUnion, "use.py", "certain", kFuture),
        between("which is then not the one above", kUnion, "kit.py", "none", kFuture),
        between("a default is read where it stands", "def line(till=Till):\n    return till\n",
                "kit.py", "certain"),
        between("a variable of a function is of nobody's interest",
                "def line():\n    till: Till = make()\n    return till\n", "use.py", "certain"),
        EdgeCase{"one that is above in either view",
                 {{"kit.py", kTill}, {"use.py", "from kit import Till\n\n\n" + kTill + kPlain}},
                 "use.py:line",
                 "use.py:Till",
                 "certain"},
        // Before 3.14 that is a NameError.
        EdgeCase{"one that nothing binds above",
                 {{"kit.py", kTill}, {"use.py", kPlain + "\n\nfrom kit import Till\n\n\n" + kTill}},
                 "use.py:line",
                 "use.py:Till",
                 "certain"},
        EdgeCase{"a library's above",
                 {{"use.py", "from lib import Till\n\n\n" + kPlain + "\n\n" + kTill}},
                 "use.py:line",
                 "use.py:Till",
                 "candidate"},
        EdgeCase{"a library's below",
                 {{"use.py", kTill + kPlain + "\n\nfrom lib import Till\n"}},
                 "use.py:line",
                 "use.py:Till",
                 "candidate"},
        EdgeCase{"of the function that takes the name",
                 {{"kit.py", kTill},
                  {"use.py", "from kit import Till\n\n\ndef Till(till: Till):\n    return till\n"}},
                 "use.py:Till",
                 "kit.py:Till",
                 "candidate"}));

const std::string kOpens = "class Till:\n    def open(self):\n        return 1\n\n\n";
const std::string kGoes = "def go(till: Till):\n    till.open()\n\n\n";

/// What `go` of use.py calls, `text` of which stands between an import of the Till of kit.py and
/// one of its own.
EdgeCase opened(const char* what, const std::string& text, const std::string& to,
                const std::string& expected, const std::string& above = "",
                const std::string& below = "") {
    return {what,
            {{"kit.py", kOpens},
             {"use.py", above + "from kit import Till\n\n\n" + text + kOpens + below}},
            "use.py:go",
            to + ":Till.open",
            expected};
}

const std::string kGives = "def give() -> Till:\n    return KEPT[0]\n\n\n";
const std::string kGiven = "def go():\n    give().open()\n";
const std::string kHolds = "class Box:\n    def __init__(self, till: Till):\n"
                           "        self.till = till\n\n    def go(self):\n"
                           "        self.till.open()\n\n\n";

/// The same of a method of the Till of use.py: its body runs, and only then has the name the class.
EdgeCase within(const char* what, const std::string& to, const std::string& expected,
                const std::string& above = "") {
    return {what,
            {{"kit.py", kOpens},
             {"use.py", above + "from kit import Till\n\n\nclass Till:\n    def open(self):\n"
                                "        return 2\n\n    def go(self, till: Till):\n"
                                "        till.open()\n"}},
            "use.py:Till.go",
            to + ":Till.open",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    WhatIsCalledOnIt, PythonAnnotations,
    ::testing::Values(
        opened("of the class above", kGoes, "kit.py", "candidate"),
        opened("of the class below", kGoes, "use.py", "candidate"),
        opened("the last, by the import that says so", kGoes, "use.py", "certain", kFuture),
        opened("which is then not the one above", kGoes, "kit.py", "none", kFuture),
        opened("of what a function gives, above", kGives, "kit.py", "candidate", "", kGiven),
        opened("of what a function gives, below", kGives, "use.py", "candidate", "", kGiven),
        opened("where nothing stands between the two", "LIMIT = 3\n\n\n", "use.py", "certain", "",
               kGoes),
        within("in a method of the class below, the one above", "kit.py", "candidate"),
        within("in a method of the class below, that one", "use.py", "candidate"),
        within("the last there too, by the import that says so", "use.py", "certain", kFuture),
        EdgeCase{"of an attribute",
                 {{"kit.py", kOpens}, {"use.py", "from kit import Till\n\n\n" + kHolds + kOpens}},
                 "use.py:Box.go",
                 "kit.py:Till.open",
                 "candidate"},
        EdgeCase{"of what a function of another file gives",
                 {{"kit.py", kOpens},
                  {"use.py", "from kit import Till\n\n\n" + kGives + kOpens},
                  {"far.py", "from use import give\n\n\n" + kGiven}},
                 "far.py:go",
                 "kit.py:Till.open",
                 "candidate"},
        EdgeCase{
            "where the one has it of the other",
            {{"kit.py", kOpens},
             {"use.py", "from kit import Till\n\n\n" + kGoes + "class Till(Till):\n    pass\n"}},
            "use.py:go",
            "kit.py:Till.open",
            "certain"},
        EdgeCase{"of a library's above",
                 {{"use.py", "from lib import Till\n\n\n" + kGoes + kOpens}},
                 "use.py:go",
                 "use.py:Till.open",
                 "candidate"},
        EdgeCase{"of a class of a module that is bound twice",
                 {{"a.py", kOpens},
                  {"b.py", kOpens},
                  {"use.py", "import a as m\n\n\ndef go(till: m.Till):\n    till.open()\n\n\n"
                             "import b as m\n"}},
                 "use.py:go",
                 "a.py:Till.open",
                 "candidate"}));

const std::string kLow = "class Low:\n    pass\n\n\n";

/// What `go` of use.py calls, where `text` stands below a star of kit.py and has a Till of its own.
EdgeCase starred(const char* what, const std::string& kit, const std::string& text,
                 const std::string& expected) {
    return {what,
            {{"kit.py", kit}, {"use.py", "from kit import *\n\n\n" + text}},
            "use.py:go",
            "use.py:Till.open",
            expected};
}

/// The same between the stars of two modules that have one, and nothing else in use.py has.
EdgeCase betweenStars(const char* what, const std::string& to, const std::string& expected,
                      const std::string& above = "") {
    return {what,
            {{"kit.py", kOpens},
             {"kat.py", kOpens},
             {"use.py", above + "from kit import *\n\n\n" + kGoes + "from kat import *\n"}},
            "use.py:go",
            to + ":Till.open",
            expected};
}

// A star binds what its module has, and a class that only stands between the two reads neither.
INSTANTIATE_TEST_SUITE_P(
    BelowAStar, PythonAnnotations,
    ::testing::Values(
        opened("an import, and what stands between names none", kLow, "use.py", "certain", "",
               kGoes),
        starred("of a module that has none", "LIMIT = 3\n", kLow + kOpens + kGoes, "certain"),
        starred("of one that has none, and read above the class", "LIMIT = 3\n", kGoes + kOpens,
                "certain"),
        starred("of a module that has one", kOpens, kLow + kOpens + kGoes, "certain"),
        starred("of one that has one, and read above the class", kOpens, kGoes + kOpens,
                "candidate"),
        betweenStars("between two, of the one above", "kit.py", "candidate"),
        betweenStars("and of the one below", "kat.py", "candidate"),
        betweenStars("the last, by the import that says so", "kat.py", "certain", kFuture),
        EdgeCase{"of a library",
                 {{"use.py", "from lib import *\n\n\n" + kLow + kOpens + kGoes}},
                 "use.py:go",
                 "use.py:Till.open",
                 "certain"},
        EdgeCase{"of a library, and read above the class",
                 {{"use.py", "from lib import *\n\n\n" + kGoes + kOpens}},
                 "use.py:go",
                 "use.py:Till.open",
                 "candidate"}));

/// What `from` of a class Box names or calls, where `text` stands in it above a `class Till` of its
/// body, and the module has one too.
EdgeCase above_its_own(const char* what, const std::string& text, const std::string& from,
                       const std::string& to, const std::string& expected,
                       const std::string& above = "") {
    return {what,
            {{"a.py", above + kOpens + "class Box:\n" + text +
                          "\n    class Till:\n        def open(self):\n            return 2\n"}},
            "a.py:Box." + from,
            "a.py:" + to,
            expected};
}

const std::string kField = "    till: Till\n";
const std::string kOrNothing = "    till: Till | None\n";
const std::string kOfField = kField + "\n    def go(self):\n        self.till.open()\n";
const std::string kGets = "    def get(self) -> Till:\n        return KEPT[0]\n";

// The body of a class binds its names as it runs, and sees those of the module until then.
INSTANTIATE_TEST_SUITE_P(
    AboveAClassOfTheBody, PythonAnnotations,
    ::testing::Values(
        above_its_own("of a field, the module's", kField, "till", "Till", "candidate"),
        above_its_own("of a field, the one below", kField, "till", "Box.Till", "candidate"),
        above_its_own("of a union, the module's", kOrNothing, "till", "Till", "candidate"),
        above_its_own("of a union, the one below", kOrNothing, "till", "Box.Till", "candidate"),
        above_its_own("of what a method gives, the module's", kGets, "get", "Till", "candidate"),
        above_its_own("of what a method gives, the one below", kGets, "get", "Box.Till",
                      "candidate"),
        above_its_own("the one below, by the import that says so", kOrNothing, "till", "Box.Till",
                      "certain", kFuture),
        above_its_own("which is then not the module's", kOrNothing, "till", "Till", "none",
                      kFuture),
        above_its_own("nor is it in quotes", "    till: \"Till\"\n", "till", "Till", "none"),
        above_its_own("a value is read where it stands", "    till = Till\n", "till", "Till",
                      "certain"),
        above_its_own("what is called on it, of the module's", kOfField, "go", "Till.open",
                      "candidate"),
        above_its_own("what is called on it, of the one below", kOfField, "go", "Box.Till.open",
                      "candidate"),
        // Before 3.14 that is a NameError.
        EdgeCase{"one that nothing else is called like",
                 {{"a.py", "class Box:\n    till: Till | None\n\n    class Till:\n"
                           "        pass\n"}},
                 "a.py:Box.till",
                 "a.py:Box.Till",
                 "certain"},
        EdgeCase{"a library's above",
                 {{"a.py", "from lib import Till\n\n\nclass Box:\n    till: Till\n\n"
                           "    class Till:\n        pass\n"}},
                 "a.py:Box.till",
                 "a.py:Box.Till",
                 "candidate"}));

const std::string kKinds = "class Till:\n    class Kind:\n        pass\n";

/// What `line` names of `m` and `p`, which use.py takes for the modules `a` and `pkg` above it and
/// for `b` and `pkh` below.
EdgeCase behind(const char* what, const std::string& text, const std::string& to,
                const std::string& expected, const std::string& above = "") {
    return {what,
            {{"a.py", kKinds},
             {"b.py", kKinds},
             {"pkg/__init__.py", ""},
             {"pkg/sub.py", kKinds},
             {"pkh/__init__.py", ""},
             {"pkh/sub.py", kKinds},
             {"use.py", above +
                            "import typing\nimport a as m\nimport pkg.sub\nimport pkh.sub\n"
                            "import pkg as p\n\n\n" +
                            text + "\n\nimport b as m\nimport pkh as p\n"}},
            "use.py:line",
            to,
            expected};
}

const std::string kOfM = "def line(till: m.Till):\n    return 1\n";
const std::string kOfP = "def line(till: p.sub.Till):\n    return 1\n";
const std::string kOrNone = "def line(till: m.Till | None):\n    return 1\n";
const std::string kPart = "def line(till: m.Till.Kind):\n    return 1\n";

INSTANTIATE_TEST_SUITE_P(
    OfAModuleBoundTwice, PythonAnnotations,
    ::testing::Values(behind("the class of the one above", kOfM, "a.py:Till", "candidate"),
                      behind("the class of the one below", kOfM, "b.py:Till", "candidate"),
                      behind("in a package, above", kOfP, "pkg/sub.py:Till", "candidate"),
                      behind("in a package, below", kOfP, "pkh/sub.py:Till", "candidate"),
                      behind("or None, above", kOrNone, "a.py:Till", "candidate"),
                      behind("or None, below", kOrNone, "b.py:Till", "candidate"),
                      behind("a class in it, above", kPart, "a.py:Till.Kind", "candidate"),
                      behind("a class in it, below", kPart, "b.py:Till.Kind", "candidate"),
                      behind("what it returns", "def line() -> m.Till:\n    return 1\n",
                             "b.py:Till", "candidate"),
                      behind("in a list", "def line(till: list[m.Till]):\n    return 1\n",
                             "b.py:Till", "candidate"),
                      behind("in an optional",
                             "def line(till: typing.Optional[m.Till]):\n    return 1\n",
                             "b.py:Till", "candidate"),
                      behind("with the import that says so", kOfM, "b.py:Till", "certain", kFuture),
                      behind("which is then not the one above", kOfM, "a.py:Till", "none", kFuture),
                      behind("a default is read where it stands",
                             "def line(till=m.Till):\n    return till\n", "a.py:Till", "certain"),
                      behind("a variable of a function is of nobody's interest",
                             "def line():\n    till: m.Till = make()\n    return till\n",
                             "b.py:Till", "certain"),
                      EdgeCase{"one class by both modules",
                               {{"a.py", kKinds},
                                {"hub.py", "from a import Till\n"},
                                {"use.py", "import a as m\n\n\n" + kOfM + "\n\nimport hub as m\n"}},
                               "use.py:line",
                               "a.py:Till",
                               "certain"},
                      // Before 3.14 that is a NameError.
                      EdgeCase{"a module that nothing binds above",
                               {{"a.py", kKinds},
                                {"b.py", kKinds},
                                {"use.py", kOfM + "\n\nimport a as m\nimport b as m\n"}},
                               "use.py:line",
                               "b.py:Till",
                               "certain"},
                      EdgeCase{"a class in a class that is bound twice, above",
                               {{"a.py", kKinds},
                                {"use.py", "from a import Till\n\n\ndef line(till: Till.Kind):\n"
                                           "    return 1\n\n\n" +
                                               kKinds}},
                               "use.py:line",
                               "a.py:Till.Kind",
                               "candidate"},
                      EdgeCase{"a class in a class that is bound twice, below",
                               {{"a.py", kKinds},
                                {"use.py", "from a import Till\n\n\ndef line(till: Till.Kind):\n"
                                           "    return 1\n\n\n" +
                                               kKinds}},
                               "use.py:line",
                               "use.py:Till.Kind",
                               "candidate"}));

} // namespace
