// What a walk over the users of users costs, counted in steps (steps.hpp): every type is asked
// once for its constructor, and every set of candidates is put back once.
#include "../index/index_fixture.hpp"
#include "engine/index/affected.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/test_evidence.hpp"
#include "index/made_by_name.hpp"
#include "index/shapes.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

/// The most growth() of work that puts its input in order: 8 * n log 8n over n log n.
constexpr double in_order = 16;

class WalkSteps : public IndexFixture {
protected:
    /// The index as a checkpoint has it: it alone keeps candidates as sets.
    indexer::SnapshotPtr reopened(const std::string& cache) {
        const auto at = options(scratch_.path() / cache);
        {
            const auto index = open(at);
            index->settle();
            index->checkpoint();
        }
        index_ = open(at);
        index_->reconcile();
        index_->load_answers();
        return index_->snapshot();
    }

    static std::vector<std::uint32_t> nodes(const indexer::IndexSnapshot& snap,
                                            const std::string& name) {
        std::vector<std::uint32_t> out;
        for (const auto row : indexer::resolve_symbol(snap, name)) {
            out.push_back(snap.row_node(row));
        }
        return out;
    }

    /// The steps of `affected` on what the `get` of each of `classes` calls, which a test runs one
    /// of.
    std::uint64_t cost_of_classes(bool script, int classes) {
        fs::remove_all(repo());
        std::string text =
            script ? "function leaf() { return 1; }\n" : "def leaf():\n    return 1\n";
        for (int i = 0; i < classes; ++i) {
            const auto n = std::to_string(i);
            text += script ? "class C" + n + " { get() { return leaf(); } own" + n +
                                 "() {} }\nexport function u" + n + "(c: C" + n +
                                 ") { return c.get(); }\n"
                           : "\n\nclass C" + n + ":\n    def get(self):\n        return leaf()\n" +
                                 "\n\ndef u" + n + "(c: C" + n + "):\n    return c.get()\n";
        }
        const std::string test = script ? "src/shop.test.ts" : "tests/test_shop.py";
        spit(repo() / (script ? "src/shop.ts" : "shop.py"), text);
        spit(repo() / test, script
                                ? "import { u0 } from './shop';\ntest('it', () => { u0(null); });\n"
                                : "from shop import u0\n\n\ndef test_it():\n    u0(1)\n");
        const auto snap = reopened("shapes" + std::to_string(classes) + test.substr(0, 3));
        const auto changed = nodes(*snap, "leaf");
        indexer::AffectedTests found;
        const auto taken =
            steps_of([&] { found = indexer::affected_tests(*snap, changed, repo()); });
        EXPECT_EQ(found.files, std::vector<std::string>{test});
        return taken;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
};

// A test file's thirty subclasses inherit one constructor: each was looked for among every
// definition of the file, for every one of them again.
TEST_F(WalkSteps, SubclassesOfOneFileAreAskedOnceForTheirConstructors) {
    const auto cost = [&](int classes) {
        fs::remove_all(repo());
        std::string text = "class Base:\n    def __init__(self):\n        self.a = 1\n";
        for (int i = 0; i < classes; ++i) {
            const auto n = std::to_string(i);
            text += "\n\nclass Of" + n + "(Base):\n    a = 1\n\n\ndef make" + n +
                    "():\n    return Of" + n + "()\n";
        }
        spit(repo() / "shop.py", text);
        const auto snap = reopened("classes" + std::to_string(classes));
        const auto seeds = nodes(*snap, "Base.__init__");
        indexer::Impact reached;
        const auto taken = steps_of([&] { reached = indexer::impact(*snap, seeds, 1, false, {}); });
        EXPECT_GE(reached.items.size(), static_cast<std::size_t>(classes));
        return taken;
    };
    EXPECT_LE(growth(cost, 40), in_order);
}

/// Callers that make up most of a walk: beside them it reads the file of each method they may
/// mean, whether it declares a test, and there are eight times as many of those.
constexpr int callers = 1'000;

// `x.go()` that may mean any of 24 methods is an edge to each: a walk that comes by all of
// them has met its callers at the first.
TEST_F(WalkSteps, CallersOfManyCandidatesArePutBackOnce) {
    const auto cost = [&](int methods) {
        fs::remove_all(repo());
        for (int i = 0; i < methods; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / ("kinds/k" + n + ".py"),
                 "class K" + n + ":\n    def go(self):\n        return " + n + "\n");
        }
        std::string text;
        for (int i = 0; i < callers; ++i) {
            text += "def c" + std::to_string(i) + "(x):\n    return x.go()\n\n\n";
        }
        spit(repo() / "use.py", text);
        const auto snap = reopened("methods" + std::to_string(methods));
        const auto seeds = nodes(*snap, "go");
        EXPECT_EQ(seeds.size(), static_cast<std::size_t>(methods));
        indexer::Impact reached;
        const auto taken = steps_of([&] { reached = indexer::impact(*snap, seeds, 2, false, {}); });
        EXPECT_EQ(reached.uncertain, static_cast<std::size_t>(callers));
        return taken;
    };
    EXPECT_LE(growth(cost, 3), 2) << "the callers are the work, and there are as many";
}

// Of a file that has none of the names, what the index keeps beside its facts says all that is
// asked of it: whether a test is in it, and which words it has. To say that there is no test at
// all, the facts of each were decoded, and `impact` took three times as long for every further
// file.
TEST_F(WalkSteps, AFileWithoutTheNameIsNotReadWhereATestIsLookedFor) {
    // What a file more adds to the question of `impact`, and to that of `explore`.
    const auto per_file = [&](bool tests) {
        const auto cost = [&](int files) {
            fs::remove_all(repo());
            for (int i = 0; i < files; ++i) {
                const auto n = std::to_string(i);
                spit(repo() / ("pkg/m" + n + ".py"), "def one" + n + "():\n    return 1\n");
                if (tests) {
                    spit(repo() / ("tests/test_m" + n + ".py"), "def test_it():\n    assert 1\n");
                }
            }
            const auto snap = reopened("none" + std::to_string(files) + (tests ? "t" : ""));
            const auto seeds = nodes(*snap, "one0");
            const auto reached = indexer::impact(*snap, seeds, 3, false, {});
            const indexer::NameScan scan{.root = repo()};
            const std::array taken{
                steps_of([&] {
                    EXPECT_EQ(indexer::test_evidence(*snap, reached, scan).any_indexed, tests);
                }),
                steps_of([&] {
                    EXPECT_EQ(indexer::test_evidence(*snap, seeds, 3, scan).front().any_indexed,
                              tests);
                })};
            const auto decode = [&] {
                for (const auto& record : snap->files()) {
                    (void)record->extracted->surface();
                }
            };
            const auto first = steps_of(decode);
            EXPECT_GT(first, 3 * steps_of(decode)) << "a question had decoded them already";
            return taken;
        };
        const auto few = cost(20);
        const auto many = cost(220);
        const std::uint64_t more = tests ? 400 : 200;
        return std::array{(many[0] - few[0]) / more, (many[1] - few[1]) / more};
    };
    const auto none = per_file(false);
    const auto with = per_file(true);
    ASSERT_GT(none[0], 0U) << "nothing was counted";
    // Only the files that have the name are gone through for what it means there.
    EXPECT_LE(with[0], 2 * none[0]);
    EXPECT_LE(with[1], 2 * none[1]);
}

// The same where each of the methods overrides another: a walk that comes by all of them asks
// for the uses of every one that is overridden, and those are the same callers.
TEST_F(WalkSteps, CallersOfManyOverriddenMethodsArePutBackOnce) {
    const auto cost = [&](int bases) {
        fs::remove_all(repo());
        for (int i = 0; i < bases; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / ("kinds/k" + n + ".py"),
                 "class K" + n + ":\n    def go(self):\n        return " + n + "\n\n\nclass S" + n +
                     "(K" + n + "):\n    def go(self):\n        return 1\n");
        }
        std::string text;
        for (int i = 0; i < callers; ++i) {
            text += "def c" + std::to_string(i) + "(x):\n    return x.go()\n\n\n";
        }
        spit(repo() / "use.py", text);
        const auto snap = reopened("bases" + std::to_string(bases));
        const auto seeds = nodes(*snap, "go");
        EXPECT_EQ(seeds.size(), static_cast<std::size_t>(bases) * 2);
        EXPECT_FALSE(indexer::overridden_by(*snap, nodes(*snap, "S0.go").front()).empty());
        indexer::Impact reached;
        const auto taken = steps_of([&] { reached = indexer::impact(*snap, seeds, 2, false, {}); });
        EXPECT_EQ(reached.uncertain, static_cast<std::size_t>(callers));
        return taken;
    };
    EXPECT_LE(growth(cost, 2), 2) << "the callers are the work, and there are as many";
}

// Where the callers of one file write a name they guess at was looked for in all references of the
// file, once for each caller.
TEST_F(WalkSteps, TheGuessesOfOneFileAreFoundInOnePass) {
    const auto cost = [&](int guesses, bool evidence) {
        fs::remove_all(repo());
        spit(repo() / "a.py", "class A:\n    def go(self):\n        return 1\n");
        spit(repo() / "b.py", "class B:\n    def go(self):\n        return 1\n");
        std::string text;
        for (int i = 0; i < guesses; ++i) {
            text += "def test_c" + std::to_string(i) + "(x):\n    return x.go()\n\n\n";
        }
        // No edge says what this one means: the places of the others are left out beside it.
        text += "def test_last(x):\n    match x:\n        case A(go=y):\n            return y\n";
        spit(repo() / "tests/test_use.py", text);
        const auto snap = reopened("guesses" + std::to_string(guesses) + (evidence ? "tests" : ""));
        const auto seeds = nodes(*snap, "A.go");
        const indexer::NameScan scan{.root = repo()};
        if (evidence) {
            const auto reached = indexer::impact(*snap, seeds, 1, false, {});
            indexer::TestEvidence tests;
            const auto taken =
                steps_of([&] { tests = indexer::test_evidence(*snap, reached, scan); });
            EXPECT_EQ(tests.possible.size(), 1U);
            if (!tests.possible.empty()) {
                EXPECT_GE(tests.possible.front().lines.size(), static_cast<std::size_t>(guesses));
            }
            return taken;
        }
        std::vector<indexer::Unproven> open;
        const auto taken =
            steps_of([&] { open = indexer::unproven_zeroes(*snap, seeds, false, scan); });
        EXPECT_EQ(open.size(), 1U);
        if (!open.empty()) {
            EXPECT_EQ(open.front().uses.unexplained.size(), 1U);
            EXPECT_EQ(open.front().guesses.size(), static_cast<std::size_t>(guesses));
        }
        return taken;
    };
    EXPECT_LE(growth([&](int n) { return cost(n, false); }, 100), linear) << "a zero";
    EXPECT_LE(growth([&](int n) { return cost(n, true); }, 100), linear) << "the tests";
}

// `export * from './part7'`, once for each file of a package: whether one of them hands a name
// on was asked of all of them for every line.
TEST_F(WalkSteps, AFileThatHandsOnManyAsksEachOfThemOnce) {
    const auto cost = [&](int files) {
        fs::remove_all(repo());
        spit(repo() / "shop/till.ts", "export function open() { return 1; }\n");
        std::string text = "export { open as start } from './till';\n";
        for (int i = 0; i < files; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / ("shop/part" + n + ".ts"), "export const p" + n + " = " + n + ";\n");
            text += "export * from './part" + n + "';\n";
        }
        spit(repo() / "shop/index.ts", text);
        spit(repo() / "use.ts", "import { start, p0 } from './shop/index';\n"
                                "export function morning() { return start() + p0; }\n");
        const auto snap = reopened("files" + std::to_string(files));
        const auto seeds = nodes(*snap, "open");
        EXPECT_EQ(seeds.size(), 1U);
        std::vector<indexer::ReferenceSite> sites;
        const auto taken = steps_of([&] { sites = indexer::alias_sites(*snap, seeds.front()); });
        EXPECT_EQ(sites.size(), 1U);
        return taken;
    };
    EXPECT_LE(growth(cost, 20), linear);
}

// A changed lockfile has every test file listed, whatever else changed: one walk says which of them
// are sure, and why. With a `main` reached, the names of what was reached are not looked for.
TEST_F(WalkSteps, AListOfEveryTestCostsOneWalk) {
    const auto cost = [&](int functions, const indexer::AffectedAsk& ask,
                          const std::string& start = "main") {
        fs::remove_all(repo());
        std::string text =
            "def " + start + "():\n    return leaf(1)\n\n\ndef leaf(x):\n    return 1\n";
        for (int i = 0; i < functions; ++i) {
            text += "\n\ndef c" + std::to_string(i) + "(x):\n    return leaf(x.run)\n";
        }
        spit(repo() / "shop.py", text);
        spit(repo() / "tests/test_other.py", "def test_other():\n    assert 1\n");
        const auto snap = reopened("every" + std::to_string(functions));
        const auto changed = nodes(*snap, "leaf");
        indexer::AffectedTests found;
        const auto taken =
            steps_of([&] { found = indexer::affected_tests(*snap, changed, repo(), ask); });
        EXPECT_TRUE(found.all);
        EXPECT_EQ(found.files, std::vector<std::string>{"tests/test_other.py"});
        return taken;
    };
    EXPECT_LE(growth([&](int n) { return cost(n, {.unknown = true}); }, 40), linear);
    const auto every = cost(300, {});
    EXPECT_LT(every * 4, cost(300, {}, "spare")) << "nothing starts it: the names are looked for";
}

// Which other definitions may be the same C++ function was looked for among all of its name, for
// each of them: most of the time that `affected` took in this repository.
TEST_F(WalkSteps, FunctionsOfOneNameAreLookedForOnce) {
    const auto cost = [&](int types) {
        fs::remove_all(repo());
        for (int i = 0; i < types; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / ("src/gate" + n + ".cpp"),
                 "struct Gate" + n + " {\n  int run() { return 1; }\n};\n");
        }
        spit(repo() / "tests/gate_test.cpp", "TEST(Gate, Runs) { EXPECT_TRUE(true); }\n");
        const auto snap = reopened("twins" + std::to_string(types));
        const auto changed = nodes(*snap, "run");
        EXPECT_EQ(changed.size(), static_cast<std::size_t>(types));
        return steps_of(
            [&] { (void)indexer::affected_tests(*snap, changed, repo(), {.depth = 1}); });
    };
    EXPECT_LE(growth(cost, 30), linear);
}

// Hundreds of Django's classes have a `get`, thousands of vscode's a `dispose`, and each was
// compared with all the others for who may stand for whom: a third of `affected`. In Python only a
// `Protocol` is given what has its members, and in TypeScript a type is asked of who has its rarest
// one.
TEST_F(WalkSteps, ClassesOfPythonWithOneMethodAreNotEachComparedWithAll) {
    EXPECT_LE(growth([&](int n) { return cost_of_classes(false, n); }, 40), linear);
}

TEST_F(WalkSteps, ClassesOfTypeScriptWithOneMethodAreNotEachComparedWithAll) {
    EXPECT_LE(growth([&](int n) { return cost_of_classes(true, n); }, 40), linear);
}

// A lockfile has a thousand definitions and as many places that write a name of one: what each
// place is in was looked for among all of them, and whether a decorator is on a function among all
// references of the file.
TEST_F(WalkSteps, AffectedAsksOnceWhatAFilesPlacesAreIn) {
    const auto cost = [&](int functions) {
        fs::remove_all(repo());
        std::string text = "class Till:\n    def shut(self):\n        return 1\n";
        for (int i = 0; i < functions; ++i) {
            text += "\n\ndef c" + std::to_string(i) + "(x):\n    return x.shut()\n";
        }
        spit(repo() / "shop.py", text);
        spit(repo() / "tests/test_other.py", "def test_other():\n    assert 1\n");
        const auto snap = reopened("functions" + std::to_string(functions));
        const auto file = snap->file_index("shop.py").value();
        std::vector<std::uint32_t> changed{snap->file_node(file)};
        for (const auto row : snap->rows_of_file(file)) {
            changed.push_back(snap->row_node(row));
        }
        indexer::AffectedTests found;
        const auto taken =
            steps_of([&] { found = indexer::affected_tests(*snap, changed, repo()); });
        EXPECT_TRUE(found.all) << "nothing outside uses the file";
        return taken;
    };
    EXPECT_LE(growth(cost, 200), linear);
}

// An attribute has the one above it from what its file's facts say, a method from an edge: asked of
// every method a walk came by, that decoded half of django's files for one `impact`. So did what
// its class stands for by shape, where no type takes one.
TEST_F(WalkSteps, WhatAMethodOverridesOrStandsForIsKnownWithoutTheFactsOfItsFile) {
    fs::remove_all(repo());
    std::string filler;
    for (int i = 0; i < 30; ++i) {
        filler += "\n\ndef p" + std::to_string(i) + "(a, b):\n    return a + b\n";
    }
    for (int i = 0; i < 20; ++i) {
        const auto n = std::to_string(i);
        spit(repo() / "app" / ("m" + n + ".py"),
             "class Till" + n + ":\n    def shut(self):\n        return 1\n" + filler);
    }
    const auto snap = reopened("facts");
    std::vector<std::uint32_t> methods;
    for (analysis::index::Row row = 0; row < snap->symbols().size(); ++row) {
        if (snap->symbols().kind[row] == analysis::graph::NodeKind::method) {
            methods.push_back(snap->row_node(row));
        }
    }
    ASSERT_EQ(methods.size(), 20U);
    const indexer::NameScan scan{.root = repo()};
    indexer::ScanTime time{scan};
    indexer::Shapes shapes(*snap, scan, time);
    for (const auto node : methods) {
        EXPECT_TRUE(indexer::overridden_by(*snap, node).empty());
        EXPECT_EQ(shapes.stood_for(node), std::vector<std::uint32_t>{});
    }
    const auto decode = [&] {
        for (const auto& record : snap->files()) {
            (void)record->extracted->surface();
        }
    };
    const auto first = steps_of(decode); // each file's facts are decoded once and kept
    const auto again = steps_of(decode);
    EXPECT_GT(first, 4 * again) << "the question had decoded them: " << first << ", " << again;
}

// An attribute of a base is that of each class built on it, and each is asked which others it is:
// every definition of its name was gone through for each of them.
TEST_F(WalkSteps, AnAttributeIsLookedForInTheClassesOfItsKinAlone) {
    const auto cost = [&](int classes) {
        fs::remove_all(repo());
        std::string text = "class Base:\n    def __init__(self):\n        self.size = 0\n";
        for (int i = 0; i < classes; ++i) {
            text += "\n\nclass Of" + std::to_string(i) +
                    "(Base):\n    def go(self):\n        self.size = 1\n";
        }
        spit(repo() / "shop.py", text);
        const auto snap = reopened("attributes" + std::to_string(classes));
        const auto all = nodes(*snap, "size");
        EXPECT_EQ(all.size(), static_cast<std::size_t>(classes) + 1);
        std::size_t above = 0;
        std::size_t below = 0;
        const auto taken = steps_of([&] {
            for (const auto node : all) {
                above += indexer::attribute_above(*snap, node).size();
                below += indexer::attribute_below(*snap, node).size();
            }
        });
        EXPECT_EQ(above, static_cast<std::size_t>(classes));
        EXPECT_EQ(below, static_cast<std::size_t>(classes)) << "each of them, past 256 too";
        return taken;
    };
    EXPECT_LE(growth(cost, 40), linear);
}

// Whether a class names a base was looked for among all classes of its file that do, for each class
// of it that a walk came by: what the next one costs says nothing of them.
TEST_F(WalkSteps, ClassesOfOneFileAreAskedOnceForTheirBases) {
    const auto cost = [&](int others) {
        fs::remove_all(repo());
        std::string text = "class First:\n    def go(self):\n        return 1\n\n\n"
                           "class Next:\n    def run(self):\n        return 1\n";
        for (int i = 0; i < others; ++i) {
            text += "\n\nclass Of" + std::to_string(i) + "(Elsewhere):\n    pass\n";
        }
        spit(repo() / "shop.py", text);
        const auto snap = reopened("alone" + std::to_string(others));
        indexer::ProgramStarts starts(*snap);
        indexer::SameNames names(*snap);
        indexer::MadeByName made(*snap, starts, names);
        const auto holds = [&](const std::string& name) {
            const auto rows = indexer::resolve_symbol(*snap, name);
            EXPECT_EQ(rows.size(), 1U);
            return steps_of([&] {
                for (const auto row : rows) {
                    EXPECT_TRUE(made.holds(row)) << name;
                }
            });
        };
        holds("First");
        return holds("Next");
    };
    const auto few = cost(10);
    const auto many = cost(2000);
    // 686 more with gcc: half a step for each of the others is less than a look at it.
    EXPECT_LE(many, few + 1'000) << few << " steps beside 10 others";
}

// Which function the label of a call stands in was looked for among all definitions of the file,
// for each label.
TEST_F(WalkSteps, ALabelIsOfItsFunctionWithoutASearch) {
    const auto cost = [&](int calls) {
        fs::remove_all(repo());
        spit(repo() / "shop.py", "def till(limit=1):\n    return limit\n");
        std::string text = "from shop import till\n";
        for (int i = 0; i < calls; ++i) {
            const auto n = std::to_string(i);
            text += "\n\ndef c" + n + "():\n    return till(limit=" + n + ")\n";
        }
        spit(repo() / "use.py", text);
        const auto snap = reopened("labels" + std::to_string(calls));
        const indexer::ParameterRef limit{snap->file_index("shop.py").value(), 0};
        std::vector<indexer::ReferenceSite> sites;
        const auto taken = steps_of([&] { sites = indexer::parameter_sites(*snap, limit); });
        EXPECT_EQ(sites.size(), static_cast<std::size_t>(calls) + 1) << "and the one in its body";
        EXPECT_EQ(sites.back().source, nodes(*snap, "c" + std::to_string(calls - 1)).front());
        return taken;
    };
    EXPECT_LE(growth(cost, 100), in_order);
}

} // namespace
} // namespace ulsp::test
