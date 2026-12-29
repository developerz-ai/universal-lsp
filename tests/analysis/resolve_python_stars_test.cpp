// What a Python module has by a name where an `import *` stands below what binds it: the statement
// that runs last does, and of a library nobody here says what it brings.
#include "edge_cases.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonStars : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonStars, BindANameAgain) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kRun = "def run():\n    return 1\n\n\n";
const std::string kGo = "\n\ndef go():\n    run()\n";

/// `go` runs the `run` of a package whose `__init__.py` is `text`; `to`, the file that has one.
EdgeCase package(const char* what, const std::string& text, const std::string& expected,
                 const std::string& to = "pkg/impl.py") {
    return {what,
            {{"pkg/__init__.py", text},
             {"pkg/impl.py", kRun},
             {"pkg/bare.py", "LIMIT = 3\n"},
             {"pkg/thin.py", "from lib import *\n"},
             {"pkg/given.py", "from lib import run\n"},
             {"use.py", "from pkg import run\n" + kGo}},
            "use.py:go",
            to + ":run",
            expected};
}

const std::string kOwn = "pkg/__init__.py";

INSTANTIATE_TEST_SUITE_P(
    OfAPackage, PythonStars,
    ::testing::Values(
        package("a definition, and below it a star", kRun + "from .impl import *\n", "candidate",
                kOwn),
        package("which has one too", kRun + "from .impl import *\n", "candidate"),
        package("a star, and below it a definition", "from .impl import *\n\n\n" + kRun, "certain",
                kOwn),
        package("and not the star's then", "from .impl import *\n\n\n" + kRun, "none"),
        package("a star that has none", kRun + "from .bare import *\n", "certain", kOwn),
        package("a star of a library", kRun + "from lib import *\n", "candidate", kOwn),
        package("one above it", "from lib import *\n\n\n" + kRun, "certain", kOwn),
        package("a star that hands on a library", kRun + "from .thin import *\n", "candidate",
                kOwn),
        package("a star that has a library's", kRun + "from .given import *\n", "candidate", kOwn),
        package("a star of a file that is not here", kRun + "from .gone import *\n", "candidate",
                kOwn),
        package("a definition that may not run",
                "from lib import *\n\nif LIMIT:\n    def run():\n        return 1\n", "candidate",
                kOwn)));

INSTANTIATE_TEST_SUITE_P(
    OfOneOfItsFiles, PythonStars,
    ::testing::Values(
        package("a star alone", "from .impl import *\n", "certain"),
        package("a library's below it", "from .impl import *\nfrom lib import *\n", "candidate"),
        package("a library's above it", "from lib import *\nfrom .impl import *\n", "certain"),
        package("a library's, or else ours",
                "try:\n    from lib import *\nexcept ImportError:\n    from .impl import *\n",
                "candidate"),
        package("an import, and below it a library's", "from .impl import run\nfrom lib import *\n",
                "candidate"),
        package("a library's, and below it an import", "from lib import *\nfrom .impl import run\n",
                "certain")));

/// The same where the file itself has the star: `text`, and `go` below it.
EdgeCase file(const char* what, const std::string& text, const std::string& to,
              const std::string& expected) {
    return {what,
            {{"pkg/__init__.py", ""}, {"pkg/impl.py", kRun}, {"use.py", text + kGo}},
            "use.py:go",
            to + ":run",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfTheFile, PythonStars,
    ::testing::Values(
        file("its definition, and below it a star", kRun + "from pkg.impl import *\n", "use.py",
             "candidate"),
        file("the star's", kRun + "from pkg.impl import *\n", "pkg/impl.py", "candidate"),
        file("its definition below the star", "from pkg.impl import *\n\n\n" + kRun, "use.py",
             "certain"),
        file("a star, and below it a library's", "from pkg.impl import *\nfrom lib import *\n",
             "pkg/impl.py", "candidate"),
        file("a library's, and below it a star", "from lib import *\nfrom pkg.impl import *\n",
             "pkg/impl.py", "certain"),
        file("an import, and below it a library's", "from pkg.impl import run\nfrom lib import *\n",
             "pkg/impl.py", "candidate"),
        // What a function defines or imports is its own.
        EdgeCase{"a function that imports it itself",
                 {{"pkg/__init__.py", ""},
                  {"pkg/impl.py", kRun},
                  {"use.py", "from lib import *\n\n\ndef go():\n    from pkg.impl import run\n\n"
                             "    run()\n"}},
                 "use.py:go",
                 "pkg/impl.py:run",
                 "certain"},
        // A settings file ends in `from .local import *`, and was read by then.
        EdgeCase{"a use at the top, above the star",
                 {{"use.py", kRun + "run()\n\nfrom lib import *\n"}},
                 "use.py",
                 "use.py:run",
                 "certain"},
        EdgeCase{"and one below it",
                 {{"use.py", kRun + "from lib import *\n\nrun()\n"}},
                 "use.py",
                 "use.py:run",
                 "candidate"}));

} // namespace
