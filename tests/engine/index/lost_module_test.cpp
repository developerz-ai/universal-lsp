// A module of Python that is not where an import says: a file was moved, and those that import it
// not yet. Each of these was a library's, so the function that they mean was used by nobody.
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

struct Lost {
    friend void PrintTo(const Lost& lost, std::ostream* out) { *out << lost.name; }

    std::string name;
    /// Beside app/desk.py, which has the function `alpha` that till.py had.
    Files files;
    Lines uses;
};

class LostModule : public NameUses, public testing::WithParamInterface<Lost> {};

TEST_P(LostModule, IsWhereANameMayBeMeant) {
    auto files = GetParam().files;
    files.emplace_back("app/desk.py", "def alpha():\n    return 1\n");
    load(files);
    EXPECT_EQ(told("app/desk.py:alpha"), GetParam().uses);
}

const std::string kPackage = "NAME = \"app\"\n";
const std::string kTaken = "from app.till import alpha\n\n\ndef go():\n    return alpha()\n";

INSTANTIATE_TEST_SUITE_P(
    OfAPackageHere, LostModule,
    testing::Values(
        Lost{"what it takes by its name",
             {{"app/__init__.py", kPackage}, {"use.py", kTaken}},
             {"use.py:1", "use.py:5"}},
        Lost{"in a function",
             {{"app/__init__.py", kPackage},
              {"use.py", "def go():\n    from app.till import alpha\n    return alpha()\n"}},
             {"use.py:2", "use.py:3"}},
        Lost{"by another name",
             {{"app/__init__.py", kPackage},
              {"use.py",
               "from app.till import alpha as first\n\n\ndef go():\n    return first()\n"}},
             {"use.py:1"}},
        Lost{"all that it has",
             {{"app/__init__.py", kPackage},
              {"use.py", "from app.till import *\n\n\ndef go():\n    return alpha()\n"}},
             {"use.py:5"}},
        Lost{"the module itself",
             {{"app/__init__.py", kPackage},
              {"use.py", "import app.till\n\n\ndef go():\n    return app.till.alpha()\n"}},
             {"use.py:5"}},
        Lost{"the module by another name",
             {{"app/__init__.py", kPackage},
              {"use.py", "import app.till as t\n\n\ndef go():\n    return t.alpha()\n"}},
             {"use.py:5"}},
        Lost{"in a file that takes a function of that name from no other module",
             {{"app/__init__.py", kPackage},
              {"app/near.py", "def alpha():\n    return 2\n\n\ndef more():\n    return 2\n"},
              {"use.py", "from app.near import more\n" + kTaken}},
             {"use.py:2", "use.py:6"}},
        Lost{"in a file of the package, which says so by a dot",
             {{"app/__init__.py", kPackage},
              {"app/near.py", "def alpha():\n    return 2\n\n\ndef more():\n    return 2\n"},
              {"app/use.py", "from .near import more\nfrom .till import alpha\n\n\ndef go():\n"
                             "    return alpha()\n"}},
             {"app/use.py:2", "app/use.py:6"}},
        Lost{"in a folder that no __init__.py makes a package of",
             {{"use.py", kTaken}},
             {"use.py:1", "use.py:5"}}));

INSTANTIATE_TEST_SUITE_P(
    OfALibrary, LostModule,
    testing::Values(Lost{"a package that is not here",
                         {{"app/__init__.py", kPackage},
                          {"use.py", "from docker.till import alpha\n\n\ndef go():\n"
                                     "    return alpha()\n"}},
                         {}},
                    Lost{"one that is called as a folder of a package is",
                         {{"app/__init__.py", kPackage},
                          {"app/docker/__init__.py", kPackage},
                          {"use.py", "from docker.till import alpha\n\n\ndef go():\n"
                                     "    return alpha()\n"}},
                         {}},
                    Lost{"what Python has before it looks for a file",
                         {{"app/__init__.py", kPackage},
                          {"os/kit.py", "LIMIT = 3\n"},
                          {"use.py", "from os.till import alpha\n\n\ndef go():\n"
                                     "    return alpha()\n"}},
                         {}}));

/// The name of a type is looked up when its text is read, and is no word of a sentence.
TEST_F(LostModule, NamedInATypeInQuotes) {
    load({{"app/__init__.py", kPackage},
          {"app/desk.py", "class Till:\n    pass\n"},
          {"use.py",
           "import app.till as t\nfrom app.till import Till\n\n\n"
           "def go(\n    a: \"Till\",\n    b: \"Till | None\",\n    c: 'dict[str, \"Till\"]',\n"
           "    d: \"list[t.Till]\",\n    e: \"the Till of ours\",\n"
           "    f: Annotated[int, \"Till | None\"],\n):\n    return 1\n"}});
    EXPECT_EQ(told("app/desk.py:Till"),
              (Lines{"use.py:2", "use.py:6", "use.py:7", "use.py:8", "use.py:9"}));
}

// A package that a folder further up has on sys.path.
TEST_F(LostModule, OfAProjectInsideTheWorkspace) {
    load({{"backend/app/__init__.py", kPackage},
          {"backend/app/desk.py", "def alpha():\n    return 1\n"},
          {"backend/tests/use.py", kTaken},
          {"far/use.py", kTaken}});
    EXPECT_EQ(told("backend/app/desk.py:alpha"),
              (Lines{"backend/tests/use.py:1", "backend/tests/use.py:5"}))
        << "far/ has no `app` of ours";
}

} // namespace
} // namespace ulsp::test
