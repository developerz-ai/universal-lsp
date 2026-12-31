// What it costs to say who resolves again for a change (resolve/invalidation.hpp): the size of
// the change and of what it concerns, not one times the other. A generated `.d.ts` has ten
// thousand names, `id` ten thousand askers. Counted in steps (steps.hpp) at N and at 8 N.
#include "project.hpp"
#include "restored.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

struct Change {
    Files before;
    Files written;
};

/// `one` for each number below `n`.
std::string each(int n, const std::function<std::string(const std::string&)>& one) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        out += one(std::to_string(i));
    }
    return out;
}

/// `name`, defined more often than a lookup looks through (kCandidateCap).
std::string crowd(const std::string& name) {
    return each(130, [&](const std::string& i) {
        return "export class Crowd" + name + i + " {\n  " + name + "() {}\n}\n";
    });
}

/// The change is given to a graph that was `saved` or built from the text of its files. The cost
/// is that of saying who resolves again, and of resolving them where it is `settled`.
std::uint64_t steps_of_change(const Change& change, bool saved, bool settled) {
    const auto& [before, written] = change;
    test::ExtractedFiles extracted;
    auto graph = std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
    test::load(*graph, before, extracted);
    if (saved) {
        graph = test::restored(*graph, before, extracted);
    }
    const auto steps = ulsp::test::steps_of([&] {
        for (const auto& [path, text] : written) {
            test::feed(*graph, path, text, extracted);
        }
        if (settled) {
            (void)graph->settle();
        }
    });
    (void)graph->settle();
    return steps;
}

void grows_with_its_size(const std::function<Change(int)>& change, int few, bool saved = false,
                         bool settled = false) {
    const auto cost = [&](int n) { return steps_of_change(change(n), saved, settled); };
    EXPECT_LE(ulsp::test::growth(cost, few), ulsp::test::linear);
}

TEST(ChangeSteps, OfAFileOfManyNames) {
    grows_with_its_size(
        [](int n) {
            return Change{{{"use.ts", "f1();\n"}}, {{"lib.d.ts", each(n, [](const std::string& i) {
                                                         return "export declare function f" + i +
                                                                "(): void;\n";
                                                     })}}};
        },
        250);
}

TEST(ChangeSteps, OfManyMembersOfOneNameThatManyAskFor) {
    grows_with_its_size(
        [](int n) {
            Change change{{{"crowd.ts", crowd("held")}}, {}};
            for (int i = 0; i < n; ++i) {
                change.before["use" + std::to_string(i) + ".ts"] = "function f(p) { p.held(); }\n";
            }
            change.written["lib.d.ts"] = each(n, [](const std::string& i) {
                return "export interface Row" + i + " {\n  held(): void;\n}\n";
            });
            return change;
        },
        60);
}

// Too few files have the name for it to be looked up in its class alone.
TEST(ChangeSteps, OfManyClassesOfOneBaseWithAMemberOfOneName) {
    grows_with_its_size(
        [](int n) {
            Change change;
            for (int i = 0; i < n; ++i) {
                change.before["use" + std::to_string(i) + ".ts"] =
                    "function f(p) { p.held(); new Model(); }\n";
            }
            change.written["lib.ts"] = each(n, [](const std::string& i) {
                return "export class Row" + i + " extends Model {\n  held() {}\n}\n";
            });
            return change;
        },
        60);
}

TEST(ChangeSteps, OfWhatManyFilesHaveANamespaceOfThatName) {
    grows_with_its_size(
        [](int n) {
            Change change{{{"crowd.ts", crowd("run")}}, {}};
            for (int i = 0; i < n; ++i) {
                change.before["use" + std::to_string(i) + ".ts"] =
                    "export namespace depot {\n  export const a = run();\n}\n";
            }
            change.written["lib.ts"] = "export function depot() {\n  function run() {}\n}\n";
            return change;
        },
        60);
}

TEST(ChangeSteps, OfManyFilesAtOnce) {
    grows_with_its_size(
        [](int n) {
            Change change{{{"crowd.ts", crowd("run")}}, {}};
            for (int i = 0; i < n; ++i) {
                const auto to = std::to_string((i + 1) % n);
                change.written["src/m" + std::to_string(i) + ".ts"] =
                    "import { other" + to + " } from './m" + to + "';\n" +
                    each(20,
                         [&](const std::string& k) { return "other" + to + "(" + k + ");\n"; }) +
                    "export function run() {}\n";
            }
            return change;
        },
        25);
}

// The definitions that one file uses take other rows in each of those it imports: its edges
// follow once, and not once for each.
TEST(ChangeSteps, OfManyFilesThatOneFileUses) {
    grows_with_its_size(
        [](int n) {
            Change change;
            change.before["hub.ts"] = each(n, [](const std::string& i) {
                return "import { f" + i + " } from './m" + i + "';\nf" + i + "();\n";
            });
            for (int i = 0; i < n; ++i) {
                const auto name = std::to_string(i);
                const std::string path = "m" + name + ".ts";
                const std::string text = "export function f" + name + "() {}\n";
                change.before[path] = text;
                change.written[path] = "function above" + name + "() {}\n" + text;
            }
            return change;
        },
        60, false, true);
}

// Whether one of its names holds a module is asked once, not for each import.
TEST(ChangeSteps, OfAFileOfManyImportsAndManyNames) {
    grows_with_its_size(
        [](int n) {
            const std::string hub = each(n, [](const std::string& i) {
                return "import { f" + i + " } from './m" + i + "';\nexport function g" + i +
                       "() {}\n";
            });
            return Change{{{"crowd.ts", crowd("run")}, {"hub.ts", hub}},
                          {{"hub.ts", hub + "export function run() {}\n"}}};
        },
        100); // 960 names are where the hash tables have just doubled, which is no growth
}

// A Python file that writes `x.held` is no writer of a JavaScript member.
TEST(ChangeSteps, OfAMemberThatManyWriteInAnotherLanguage) {
    grows_with_its_size(
        [](int n) {
            Change change{{{"crowd.ts", crowd("held")}}, {}};
            for (int i = 0; i < n; ++i) {
                change.before["job" + std::to_string(i) + ".py"] = "def f(x):\n    x.held = 1\n";
            }
            change.written["lib.ts"] = "export class One {\n  held() {}\n}\n";
            return change;
        },
        250, true);
}

TEST(ChangeSteps, OfManyClassesAmongManySavedFiles) {
    grows_with_its_size(
        [](int n) {
            Change change{{{"crowd.ts", crowd("held")}}, {}};
            for (int i = 0; i < n; ++i) {
                change.before["m" + std::to_string(i) + ".ts"] = "export const a = 1;\n";
            }
            change.written["lib.d.ts"] = each(n, [](const std::string& i) {
                return "export interface Row" + i + " {\n  held(): void;\n}\n";
            });
            return change;
        },
        60, true);
}

// What the extensions of a saved file are written on is told by its imports: they are read once for
// all that have the name, not for each.
TEST(ChangeSteps, OfACallOfANameThatOneSavedFileHasManyExtensionsOf) {
    const auto cost = [](int imports, const std::string& definitions) {
        const std::string use = "package shop\nclass Store\nfun f(s: Store) {\n";
        Change change{{{"Use.kt", use + "}\n"}}, {{"Use.kt", use + "  s.put()\n}\n"}}};
        change.before["Lib.kt"] =
            "package shop\n" +
            each(imports, [](const std::string& i) { return "import lib" + i + ".T" + i + "\n"; }) +
            definitions;
        return steps_of_change(change, true, true);
    };
    // What a thousand imports add, whatever else the definitions cost.
    const auto added = [&](const std::string& definitions) {
        return cost(1000, definitions) - cost(0, definitions);
    };
    const auto extensions = [](int n) {
        return each(n, [](const std::string& i) { return "fun U" + i + ".put() {}\n"; });
    };
    const std::uint64_t of_none = added("fun put() {}\n");
    const std::uint64_t of_one = added(extensions(1));
    const std::uint64_t of_many = added(extensions(100));
    ASSERT_GE(of_one, of_none + 1000) << "the imports are read where no step is counted";
    EXPECT_LE(of_many - of_none, 3 * (of_one - of_none))
        << of_one << " steps for one extension, " << of_many << " for a hundred, " << of_none
        << " for a function";
}

// Which fields the body of a Python class declares is asked for each keyword of `Till(f1=1, ..)`:
// what one more of them costs says nothing of how many fields the class has.
TEST(ChangeSteps, OfManyKeywordsOfAClassOfManyFields) {
    const auto cost = [](int keywords, int fields) {
        Change change{{{"use.py", "from lib import Till\n"}}, {}};
        change.before["lib.py"] =
            "class Base:\n    def __init__(self, **given):\n        pass\n\n\n@made\nclass "
            "Till(Base):\n" +
            each(fields, [](const std::string& i) { return "    f" + i + ": int = 0\n"; });
        std::string call = "from lib import Till\nTill(";
        for (int i = 1; i <= keywords; ++i) { // the last ones: every field is before them
            call += "f" + std::to_string(fields - i) + "=1, ";
        }
        change.written["use.py"] = call + ")\n";
        return steps_of_change(change, false, true);
    };
    const auto added = [&](int fields) { return cost(50, fields) - cost(1, fields); };
    const auto of_few = added(100);
    const auto of_many = added(10'000);
    ASSERT_GE(cost(1, 10'000), cost(1, 100) + 9'900)
        << "the fields are read where no step is counted";
    EXPECT_LE(of_many, 2 * of_few) << of_few << " steps with a hundred fields";
}

// Who names a parameter with a keyword is told when the definitions above it move. One that did,
// and calls it no more, is none of them.
TEST(ChangeSteps, OfAConstructorThatManyFilesOnceCalled) {
    constexpr int callers = 400;
    const std::string init = "    def __init__(self, side): ...\n";
    const auto cost = [&](const std::string& call) {
        const auto path = [](int i) { return "use" + std::to_string(i) + ".py"; };
        Files before{{"base.py", "class Box:\n" + init}};
        for (int i = 0; i < callers; ++i) {
            before[path(i)] = "from base import Box\n\n" + call + "\n";
        }
        graph::CodeGraph graph(parse::LanguageRegistry::builtin());
        test::load(graph, before);
        EXPECT_EQ(graph.resolver().keyword_targets(*graph.resolver().find(path(0))).size(),
                  call == "Box(1)" ? 0U : 1U);
        for (int i = 0; i < callers; ++i) {
            test::feed(graph, path(i), "from base import Box\n");
        }
        (void)graph.settle();
        return ulsp::test::steps_of([&] {
            test::feed(graph, "base.py", "class Box:\n    tint = 1\n" + init);
            (void)graph.settle();
        });
    };
    const auto without = cost("Box(1)");
    EXPECT_LE(cost("Box(side=1)"), without + std::uint64_t{10} * callers) << without;
}

TEST(ChangeSteps, OfManyMembersWrittenAmongManySavedFiles) {
    grows_with_its_size(
        [](int n) {
            Change change;
            for (int i = 0; i < n; ++i) {
                change.before["m" + std::to_string(i) + ".js"] = "export const a = 1;\n";
            }
            change.written["lib.js"] =
                "export function fill(api) {\n" +
                each(n,
                     [](const std::string& i) { return "  api.member" + i + " = " + i + ";\n"; }) +
                "}\n";
            return change;
        },
        60, true);
}

// Read, resolved, and resolved again in the specs that ask for one. Each `let` has a name of its
// own: with one for all, every use of it looks through all of them, made by a factory or not.
TEST(ChangeSteps, OfAFileOfManyFactoriesThatManyAskFor) {
    grows_with_its_size(
        [](int n) {
            const auto all = [n](const std::function<std::string(const std::string&)>& one) {
                return "FactoryBot.define do\n" + each(n, one) + "end\n";
            };
            Change change;
            change.before["app/rows.rb"] = each(n, [](const std::string& i) {
                return "class Row" + i + "\n  def held" + i + "\n  end\nend\n";
            });
            change.before["spec/a_spec.rb"] = each(n, [](const std::string& i) {
                return "describe \"" + i + "\" do\n  let(:made" + i + ") { create(:late" + i +
                       ") }\n  it(\"is held\") { made" + i + ".held" + i + " }\nend\n";
            });
            change.before["spec/factories.rb"] = all([](const std::string& i) {
                return "  factory :late" + i + ", class: \"Row" + i + "\"\n";
            });
            change.written["spec/factories.rb"] = all([](const std::string& i) {
                return "  factory :row" + i + ", aliases: [:line" + i + "] do\n    line" + i +
                       "\n    factory :late" + i + "\n  end\n";
            });
            return change;
        },
        60, false, true);
}

} // namespace
