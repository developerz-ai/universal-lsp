// What many ways lead to is looked at once, not once a way, and what one name is asked for is
// not looked for among all the others: Rust modules, included headers, the names of a file.
// Counted in steps (steps.hpp).
#include "analysis/resolve/resolver.hpp"
#include "steps.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;

constexpr int kFew = 250;

/// Of files with the same text once: what is counted is the looking up, and the extraction of
/// thousands of them was most of what a test cost.
std::shared_ptr<const resolve::FactsSource> facts(const std::string& language,
                                                  const std::string& text) {
    static std::map<std::pair<std::string, std::string>, std::shared_ptr<const extract::FileFacts>>
        known;
    auto& its = known[{language, text}];
    if (!its) {
        its = std::make_shared<const extract::FileFacts>(test::extract(language, text));
    }
    return resolve::in_memory(its);
}

/// What the imports and references of `files` cost to look up, their extraction left out.
std::uint64_t steps_to_resolve(const std::string& language, const Files& files) {
    resolve::Resolver resolver{parse::LanguageRegistry::builtin()};
    for (const auto& [path, text] : files) {
        (void)resolver.upsert(path, facts(language, text));
    }
    const auto taken = ulsp::test::steps_of([&] { resolver.resolve([](auto, auto) {}); });
    EXPECT_TRUE(resolver.cut_short().empty());
    return taken;
}

std::string repeated(int n, const std::function<std::string(int)>& one) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        out += one(i);
    }
    return out;
}

/// `mod a;` and `mod a { .. }` side by side, `depth` times one in the other.
std::string both_forms(int depth) {
    return repeated(depth, [](int) { return "mod a;\nmod a {\n"; }) +
           repeated(depth, [](int) { return "}\n"; });
}

// An `#[cfg]` keeps one of the two forms, so either may lead on, and at each level both lead to
// the same modules: twice the ways a level, and a level more is a module or two more.
TEST(ResolveWays, RustModulesOfBothForms) {
    const auto cost = [](int depth, bool from_above) {
        Files files{{"src/lib.rs", both_forms(depth) + "fn g() {}\n"}};
        std::string dir = "src/";
        for (int level = 1; level <= depth; ++level) {
            files[dir + "a.rs"] = both_forms(depth - level) + (level == depth ? "mod z;\n" : "");
            dir += "a/";
        }
        const auto path =
            from_above ? "crate::" : repeated(depth + 1, [](int) { return "super::"; });
        files[dir + "z.rs"] = "fn f() { " + path + "g(); }\n";
        return static_cast<double>(steps_to_resolve("rust", files));
    };
    for (const bool from_above : {true, false}) {
        const auto shallow = cost(7, from_above);
        EXPECT_GT(shallow, 0);
        EXPECT_LE(cost(14, from_above), 32 * shallow) << (from_above ? "crate::" : "super::");
    }
}

// Every `#if` of the root is one more way to each header below, and none has all the ways
// before it to look through.
TEST(ResolveWays, HeadersIncludedUnderManyIfs) {
    const auto cost = [](int n) {
        return steps_to_resolve(
            "cpp",
            {{"main.cpp", repeated(n, [](int) { return "#if X\n#include \"o.hpp\"\n#endif\n"; }) +
                              "int f() { return g(); }\n"},
             {"o.hpp", "#pragma once\n#include \"p.hpp\"\n"},
             {"p.hpp", "#pragma once\nint g();\n"}});
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

TEST(ResolveWays, HeadersInAChainThatAllIncludeOne) {
    const auto cost = [](int n) {
        const auto header = [](int i) { return "h" + std::to_string(i) + ".hpp"; };
        Files files{{"main.cpp", "#include \"h0.hpp\"\nint f() { return g(); }\n"},
                    {"p.hpp", "#pragma once\nint g();\n"},
                    {header(n), "#pragma once\n"}};
        for (int i = 0; i < n; ++i) {
            files[header(i)] =
                "#pragma once\n#include \"p.hpp\"\n#include \"" + header(i + 1) + "\"\n";
        }
        return steps_to_resolve("cpp", files);
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

TEST(ResolveWays, InlineNamespacesOfOneNamespace) {
    const auto cost = [](int n) {
        return steps_to_resolve("cpp", {{"main.cpp", repeated(n, [](int i) {
                                                         return "inline namespace n" +
                                                                std::to_string(i) + " {}\n";
                                                     }) + "void g();\nvoid f() { g(); }\n"}});
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

/// What it costs to take in `text` as "a" once `before` is there.
std::uint64_t steps_to_take_in(const std::string& language, const Files& before,
                               const std::string& text) {
    resolve::Resolver resolver{parse::LanguageRegistry::builtin()};
    for (const auto& [path, old] : before) {
        (void)resolver.upsert(path, facts(language, old));
    }
    const auto read = facts(language, text);
    return ulsp::test::steps_of([&] { (void)resolver.upsert("a", read); });
}

// Which class an extension is written on, an import of the file may say.
TEST(ResolveWays, ExtensionsWrittenOnImportedNames) {
    const auto cost = [](int n) {
        const auto name = [](int i) { return "T" + std::to_string(i); };
        return steps_to_take_in(
            "kotlin", {}, "package q\n" + repeated(n, [&](int i) {
                              return "import p.S as " + name(i) + "\n";
                          }) + repeated(n, [&](int i) { return "fun " + name(i) + ".g() {}\n"; }));
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

// As many files come as there are that import something of their name: the imports of each
// that waits are resolved for all of them at once.
TEST(ResolveWays, NewFilesOfANameThatManyImport) {
    const auto cost = [](int n) {
        resolve::Resolver resolver{parse::LanguageRegistry::builtin()};
        const auto user = facts("typescript", "import { f } from './index';\nf();\n");
        const auto index = facts("typescript", "export function g() {}\n");
        for (int i = 0; i < n; ++i) {
            (void)resolver.upsert("use" + std::to_string(i) + "/a.ts", user);
        }
        resolver.resolve([](auto, auto) {});
        const auto before = resolver.files_resolved();
        const auto taken = ulsp::test::steps_of([&] {
            for (int i = 0; i < n; ++i) {
                (void)resolver.upsert("new" + std::to_string(i) + "/index.ts", index);
            }
            resolver.resolve([](auto, auto) {});
        });
        EXPECT_EQ(resolver.files_resolved() - before, static_cast<std::uint64_t>(n));
        return taken;
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

// A file saved gives up its names first: one it has many times, and another file too.
TEST(ResolveWays, OneNameDefinedOverAndOver) {
    const auto cost = [](int n) {
        const auto text = repeated(n, [](int) { return "def g(): pass\n"; });
        return steps_to_take_in("python", {{"a", text}, {"b", text}}, text + "def f(): pass\n");
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

// `client` of a plugin, which no import here shows, and which many test files have one of for
// themselves.
TEST(ResolveWays, FixturesOfANameThatManyTestsTake) {
    const auto cost = [](int n) {
        const std::string own = "import pytest\n\n\n@pytest.fixture\ndef client(): ...\n\n\n"
                                "def test_own(client): ...\n";
        Files files{{"apart/test_all.py", repeated(n, [](int i) {
                         return "def test_" + std::to_string(i) + "(client): ...\n";
                     })}};
        for (int i = 0; i < n; ++i) {
            files["own" + std::to_string(i) + "/test_a.py"] = own;
        }
        return steps_to_resolve("python", files);
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

// Whether a `run` runs its block on another object is asked of all that are called so.
TEST(ResolveWays, BlocksGivenToAMethodThatManyClassesHave) {
    const auto cost = [](int n) {
        Files files{{"use.rb", "class Use\n  def get(n)\n  end\n" + repeated(n, [](int i) {
                                   return "  def use" + std::to_string(i) +
                                          "\n    all.run { get 1 }\n  end\n";
                               }) + "end\n"}};
        for (int i = 0; i < n; ++i) {
            const auto name = std::to_string(i);
            files["c" + name + ".rb"] = "class C" + name + "\n  def run\n    yield\n  end\nend\n";
        }
        return steps_to_resolve("ruby", files);
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

// Two bases a class, each a class of both of the layer above: twice the ways up a layer, and a
// layer more is two classes more. Who has the member is asked, and what the method overrides.
TEST(ResolveWays, BasesInLayersThatShareTheLayerAbove) {
    const auto cost = [](const std::string& language, const std::string& open,
                         const std::string& body, const std::string& user, int layers) {
        std::string text = "class L0" + body + "class R0" + body;
        for (int i = 1; i < layers; ++i) {
            const auto above = std::to_string(i - 1);
            for (const std::string side : {"L", "R"}) {
                std::string bases = open;
                bases.replace(bases.find('#'), 1, above).replace(bases.find('#'), 1, above);
                text += "class " + side + std::to_string(i) + bases + body;
            }
        }
        std::string last = user;
        last.replace(last.find('#'), 1, std::to_string(layers - 1));
        return steps_to_resolve(language, {{"a", text + last}});
    };
    const auto python = [&](int layers) {
        return cost("python", "(L#, R#)", ":\n    def own(self): ...\n",
                    "class U(L#):\n    def go(self):\n        self.hit()\n"
                    "    def hit2(self): ...\n"
                    "class V:\n    def hit(self): ...\n    def hit2(self): ...\n",
                    layers);
    };
    const auto cpp = [&](int layers) {
        return cost("cpp", " : public L#, public R#", " { void own(); };\n",
                    "class U : L# { void go() { hit(); } void hit2(); };\n"
                    "class V { virtual void hit(); virtual void hit2(); };\n",
                    layers);
    };
    constexpr int kLayers = 7; // eight times as many are still a chain that is walked
    EXPECT_LE(ulsp::test::growth(python, kLayers), 2 * ulsp::test::linear);
    EXPECT_LE(ulsp::test::growth(cpp, kLayers), 2 * ulsp::test::linear);
}

/// The steps of `uses` uses of one name of which every other is proven, in one function or `apart`,
/// each two in one of their own.
std::uint64_t steps_of_uses(bool apart, int uses) {
    const auto body = repeated(uses, [&](int i) {
        const auto next = "  till().open();\n}\nexport function go" + std::to_string(i) + "() {\n";
        return (i % 2 == 0 ? "  till().open();\n" : "  other().open();\n") + (apart ? next : "");
    });
    return steps_to_resolve(
        "typescript", {{"till.ts", "export class Till { open() { return 1; } }\n"
                                   "export function till(): Till { return new Till(); }\n"},
                       {"use.ts", "import { till } from './till';\nimport { other } from 'lib';\n"
                                  "export function go() {\n" +
                                      body + "}\n"}});
}

// Which of the uses of a name in one function are proven is kept where not all of them are: a list
// of them, and none is looked for in it.
TEST(ResolveWays, UsesOfOneNameThatAreNotAllProven) {
    const auto in_one = [](int uses) { return steps_of_uses(false, uses); };
    EXPECT_LE(ulsp::test::growth(in_one, 5 * kFew), ulsp::test::linear);
}

TEST(ResolveWays, FunctionsWithUsesThatAreNotAllProven) {
    const auto in_many = [](int uses) { return steps_of_uses(true, uses); };
    EXPECT_LE(ulsp::test::growth(in_many, kFew), ulsp::test::linear);
}

} // namespace
