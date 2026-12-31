// What a name is in one arm of an `if` or a `try` at the top of a module, where another arm binds
// it as well: of an `if` only one runs, and what a statement of an arm itself binds is bound by
// then.
#include "edge_cases.hpp"

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonArms : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonArms, SeeWhatRunsWithThem) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// What `go` of use.py, which is `text`, calls: the `run` of `to`.
EdgeCase calls(const char* what, const std::string& text, const std::string& to,
               const std::string& expected) {
    return {what,
            {{"kit.py", "def run():\n    return 1\n"}, {"use.py", text}},
            "use.py:go",
            to + ":run",
            expected};
}

const std::string kRun = "    def run():\n        return 2\n\n";
const std::string kGo = "    def go():\n        run()\n\n";
const std::string kKit = "    from kit import run\n\n";
const std::string kOwn = "def run():\n    return 2\n\n\n";

INSTANTIATE_TEST_SUITE_P(
    OfAnIf, PythonArms,
    ::testing::Values(
        calls("its own", "if NEW:\n" + kRun + kGo + "else:\n" + kKit, "use.py", "certain"),
        calls("and not the other's", "if NEW:\n" + kRun + kGo + "else:\n" + kKit, "kit.py", "none"),
        calls("whichever is above", "if NEW:\n" + kKit + "else:\n" + kRun + kGo, "use.py",
              "certain"),
        calls("its own import", "if NEW:\n" + kKit + kGo + "else:\n" + kRun, "kit.py", "certain"),
        calls("and no function of the other", "if NEW:\n" + kKit + kGo + "else:\n" + kRun, "use.py",
              "none"),
        calls("of an elif", "if NEW:\n" + kKit + "elif OLD:\n" + kRun + kGo + "else:\n" + kKit,
              "use.py", "certain"),
        calls("by a star", "if NEW:\n    from kit import *\n\n" + kGo + "else:\n" + kRun, "kit.py",
              "certain"),
        calls("one further in",
              "if NEW:\n" + kRun + "    if FAST:\n        def go():\n            run()\n\nelse:\n" +
                  kKit,
              "use.py", "certain"),
        calls("what stands below all of it", "if NEW:\n" + kRun + kGo + "\nfrom kit import run\n",
              "kit.py", "certain"),
        calls("what another `if` may bind below", "if NEW:\n" + kRun + kGo + "if OLD:\n" + kKit,
              "kit.py", "candidate"),
        calls("what one further in may bind",
              "if NEW:\n" + kRun + "    if FAST:\n    " + kKit + kGo, "kit.py", "candidate"),
        calls("a function in no arm is of either",
              "if NEW:\n" + kRun + "else:\n" + kKit + "\ndef go():\n    run()\n", "use.py",
              "candidate"),
        calls("as is one whose arm a loop goes through again",
              "for each in ALL:\n    if each:\n    " + kKit +
                  "    else:\n        def run():\n            return 2\n\n"
                  "        def go():\n            run()\n",
              "kit.py", "candidate"),
        EdgeCase{"a module",
                 {{"a.py", "def run():\n    return 1\n"},
                  {"b.py", "def run():\n    return 1\n"},
                  {"use.py", "if NEW:\n    import a as m\n\n    def go():\n        m.run()\n\n"
                             "else:\n    import b as m\n"}},
                 "use.py:go",
                 "a.py:run",
                 "certain"},
        EdgeCase{"what a parameter has",
                 {{"kit.py", "class Till:\n    def open(self):\n        return 1\n"},
                  {"use.py", "if NEW:\n    from kit import Till\n\n    def go(till: Till):\n"
                             "        till.open()\n\nelse:\n    class Till:\n"
                             "        def open(self):\n            return 2\n"}},
                 "use.py:go",
                 "kit.py:Till.open",
                 "certain"}));

INSTANTIATE_TEST_SUITE_P(
    OfATry, PythonArms,
    ::testing::Values(
        calls("what the except binds", "try:\n" + kKit + "except ImportError:\n" + kRun + kGo,
              "use.py", "certain"),
        calls("which hides what the try did",
              "try:\n" + kKit + "except ImportError:\n" + kRun + kGo, "kit.py", "none"),
        calls("the try may have, where the except binds none yet",
              "try:\n" + kKit + "    import far\nexcept ImportError:\n" + kGo +
                  "    if OLD:\n    " + "    def run():\n            return 2\n",
              "kit.py", "candidate"),
        calls("an except may bind it again", "try:\n" + kKit + kGo + "except ImportError:\n" + kRun,
              "use.py", "candidate"),
        calls("of two of them one runs",
              "try:\n    import far\nexcept ImportError:\n" + kKit + "except OSError:\n" + kRun +
                  kGo,
              "kit.py", "none"),
        calls("but both of a group",
              "try:\n    import far\nexcept* ImportError:\n    if OLD:\n    " + kKit +
                  "except* OSError:\n    if NEW:\n        def run():\n" +
                  "            return 2\n\n" + kGo,
              "kit.py", "candidate"),
        // The `else` runs once the try is at its end.
        calls("the else has what the try binds",
              kOwn + "try:\n" + kKit + "except ImportError:\n    pass\nelse:\n" + kGo, "kit.py",
              "certain"),
        calls("and not what is above both",
              kOwn + "try:\n" + kKit + "except ImportError:\n    pass\nelse:\n" + kGo, "use.py",
              "none"),
        calls("what the try only may bind",
              kOwn + "try:\n    if NEW:\n    " + kKit + "except ImportError:\n    pass\nelse:\n" +
                  kGo,
              "use.py", "candidate"),
        calls("and what the except binds, the else has not",
              "try:\n    import far\nexcept ImportError:\n" + kKit + "else:\n" + kRun + kGo,
              "kit.py", "none")));

const std::string kBases = "class Old:\n    def open(self):\n        return 1\n\n\n"
                           "class New:\n    def open(self):\n        return 1\n";

/// far.py calls what a `Box` has that stands in an arm of use.py.
EdgeCase inherits(const char* what, const std::string& to, const std::string& expected) {
    return {what,
            {{"kit.py", kBases},
             {"use.py", "if NEW:\n    from kit import New as Base\n\n    class Box(Base):\n"
                        "        pass\n\nelse:\n    from kit import Old as Base\n"},
             {"far.py", "from use import Box\n\n\ndef go():\n    Box().open()\n"}},
            "far.py:go",
            "kit.py:" + to + ".open",
            expected};
}

INSTANTIATE_TEST_SUITE_P(OfAClass, PythonArms,
                         ::testing::Values(inherits("the base of its arm", "New", "certain"),
                                           inherits("and not of the other", "Old", "none")));

} // namespace
