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

/// A base gives its objects a `store`, `n` classes below it read theirs, each in a file of its own,
/// and give them another by `fill`.
std::uint64_t below_one(int n, const std::string& fill) {
    return ulsp::test::steps_of([&] {
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::feed(g, "store.py", "class Store:\n    def open(self):\n        pass\n");
        test::feed(g, "box.py",
                   "from store import Store\n\n\nclass Box:\n    def __init__(self):\n"
                   "        self.store = Store()\n");
        for (int i = 0; i < n; ++i) {
            const auto k = std::to_string(i);
            test::feed(g, "low" + k + ".py",
                       "from box import Box\n\n\nclass Low" + k + "(Box):\n" + fill +
                           "    def go(self):\n        self.store.open()\n");
        }
        (void)g.settle();
    });
}

// Who may write an attribute is asked for each class that it is read of (written_elsewhere.cpp),
// and not of each class for each other one.
TEST(PythonGivenSteps, AreAsManyAsTheClassesThatReadIt) {
    for (const std::string fill :
         {"", "    def fill(self, store):\n        self.store = store\n\n"}) {
        const auto cost = [&](int n) { return below_one(n, fill); };
        EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear) << fill;
    }
}

// Nor is a class gone through for each attribute that is read: here the last of `n` and more that
// its `__init__` gives. What the class costs once, which is read of in any case, is no part of it.
// Eight times as many took 7.6 times the steps and take 3.1: what an answer of the type engine says
// it rests on grows with the method, and each of that is asked about.
TEST(PythonGivenSteps, AreNotThoseOfAllThatTheMethodGives) {
    constexpr int kReads = 100;
    const auto cost = [](int n) {
        std::string box = "from store import Store\n\n\nclass Box:\n    def __init__(self):\n";
        std::string more;
        for (int i = 0; i < n + kReads; ++i) {
            const auto name = "s" + std::to_string(i);
            box += "        self." + name + " = Store()\n";
            more += i < n ? "" : "    box." + name + ".open()\n";
        }
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::feed(g, "store.py", "class Store:\n    def open(self):\n        pass\n");
        test::feed(g, "box.py", box);
        (void)g.settle();
        const auto read_by = [&](const std::string& path, const std::string& reads) {
            return ulsp::test::steps_of([&] {
                test::feed(g, path,
                           "from box import Box\n\n\ndef go(box: Box):\n    box.s0.open()\n" +
                               reads);
                (void)g.settle();
            });
        };
        const auto one = read_by("one.py", "");
        const auto all = read_by("all.py", more);
        return all - one;
    };
    EXPECT_LE(ulsp::test::growth(cost, 250), 5);
}

INSTANTIATE_TEST_SUITE_P(Of, PythonSteps,
                         testing::Values("def run():\n    pass\n", "run = other()\n",
                                         "if FAST:\n    run = other()\n",
                                         "if FAST:\n    def run():\n        pass\n",
                                         "def run():\n    pass\n\n\nrun = wrap(run)\n",
                                         "from kit import run\n"));

} // namespace
