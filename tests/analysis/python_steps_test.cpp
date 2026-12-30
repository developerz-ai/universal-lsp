// What the calls of a name cost that a Python module binds again and again, as a generated one
// does: counted in steps (steps.hpp) at N and at 8 N statements, with three calls for each fourth
// of them. No call goes through all the statements: past as many as are listed they say nothing.
#include "project.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

/// More than are gone through (4 * kCandidateCap), or few would cost less a call than many.
constexpr int kFew = 130;

class PythonSteps : public testing::TestWithParam<const char*> {};

TEST_P(PythonSteps, AreNoneForEachStatementOfTheName) {
    const auto times = [](int n, const std::string& text) {
        std::string out;
        for (int i = 0; i < n; ++i) {
            out += text;
        }
        return out;
    };
    const auto cost = [&](int n) {
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::feed(g, "made.py", times(n, GetParam()));
        (void)g.settle();
        return ulsp::test::steps_of([&] {
            test::feed(g, "use.py",
                       "import made\nfrom made import run\n\n\ndef go():\n" +
                           times(n / 4, "    run()\n    made.run()\n    run.open()\n"));
            (void)g.settle();
        });
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

TEST_P(PythonSteps, AreNoneForEachStatementInTheFileItself) {
    const auto cost = [&](int n) {
        std::string text = "import made\n\n\n";
        for (int i = 0; i < n; ++i) {
            text += std::string(GetParam()) + "\n\ndef go" + std::to_string(i) +
                    "():\n    run()\n    run.open()\n\n\nrun()\n";
        }
        return ulsp::test::steps_of([&] {
            graph::CodeGraph g{parse::LanguageRegistry::builtin()};
            test::feed(g, "use.py", text);
            (void)g.settle();
        });
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

INSTANTIATE_TEST_SUITE_P(Of, PythonSteps,
                         testing::Values("def run():\n    pass\n", "run = other()\n",
                                         "if FAST:\n    run = other()\n",
                                         "if FAST:\n    def run():\n        pass\n",
                                         "def run():\n    pass\n\n\nrun = wrap(run)\n",
                                         "from kit import run\n"));

} // namespace
