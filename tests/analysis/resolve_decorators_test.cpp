// What a decorator behind a name is: `@lib.mark` is the `mark` of `lib`, as in `lib.mark()`, be it
// a module's function or an object's method.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class Decorators : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Decorators, AreFoundThroughWhatStandsBeforeThem) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kMark = "def mark(f=None):\n    return f\n";

EdgeCase python(const char* what, const std::string& use, const std::string& to,
                const std::string& expected = "certain", const std::string& from = "") {
    return {what,
            {{"lib/__init__.py", "from lib.marks import mark\n"},
             {"lib/marks.py", kMark},
             {"other.py", kMark},
             {"shelf.py", "class Shelf:\n    def mark(self, f=None):\n        return f\n\n\n"
                          "class Other:\n    def mark(self):\n        return 1\n\n\n"
                          "shelf = Shelf()\n"},
             {"use.py", use}},
            "use.py" + from,
            to,
            expected};
}

EdgeCase typescript(const char* what, const std::string& use) {
    const std::string mark = "export function mark(): any { return null; }\n";
    return {what,
            {{"lib.ts", mark}, {"other.ts", mark}, {"use.ts", use}},
            "use.ts",
            "lib.ts:mark",
            "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    ModulesAndObjects, Decorators,
    ::testing::Values(
        python("a module's", "from lib import marks\n\n\n@marks.mark\ndef go():\n    pass\n",
               "lib/marks.py:mark"),
        python("one with arguments",
               "from lib import marks\n\n\n@marks.mark(1)\ndef go():\n    pass\n",
               "lib/marks.py:mark"),
        python("one that a package hands on", "import lib\n\n\n@lib.mark()\ndef go():\n    pass\n",
               "lib/marks.py:mark"),
        python("a module by its path",
               "import lib.marks\n\n\n@lib.marks.mark\ndef go():\n    pass\n", "lib/marks.py:mark"),
        python("on a method",
               "from lib import marks\n\n\nclass Row:\n    @marks.mark\n    def go(self):\n"
               "        pass\n",
               "lib/marks.py:mark", "certain", ":Row"),
        python("an object's method",
               "from shelf import Shelf\n\nshelf = Shelf()\n\n\n@shelf.mark\ndef go():\n    pass\n",
               "shelf.py:Shelf.mark"),
        python("that of another file's object",
               "from shelf import shelf\n\n\n@shelf.mark(1)\ndef go():\n    pass\n",
               "shelf.py:Shelf.mark"),
        python("one of an object that no one says the class of",
               "def fill(shelf):\n    @shelf.mark\n    def go():\n        pass\n",
               "shelf.py:Shelf.mark", "candidate", ":fill"),
        // No decorator: a product of matrices.
        python("behind an operator", "import lib\n\n\ndef go(rows):\n    return rows @lib.mark()\n",
               "lib/marks.py:mark", "certain", ":go"),
        typescript("TypeScript's",
                   "import * as lib from \"./lib\";\n\n@lib.mark()\nexport class Row {}\n")));

} // namespace
