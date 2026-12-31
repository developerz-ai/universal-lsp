// What a module that hands on N names costs, whichever way it says them: an icon library's
// index has thousands. Counted in steps (steps.hpp) at N and at 8 N; each name was looked
// for in every import of the file. And what a name costs that N modules may have, or hand on, one
// to the next.
#include "project.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

constexpr int kFew = 60;

/// `one` for each of `n` names.
std::string each(int n, const std::function<std::string(const std::string&)>& one) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        out += one("Icon" + std::to_string(i));
    }
    return out;
}

std::string clause(int n) {
    return "{\n" + each(n, [](const std::string& x) { return x + ",\n"; }) + "}";
}

/// `index` hands on `n` names of all.ts, and app.ts calls each of them through it.
void grows_with_its_names(const std::function<std::string(int)>& index, bool found = true) {
    const auto cost = [&](int n) {
        const Files files{
            {"all.ts", each(n, [](const auto& x) { return "export function " + x + "() {}\n"; })},
            {"index.ts", index(n)},
            {"app.ts", "import " + clause(n) + " from './index';\n" +
                           each(n, [](const auto& x) { return x + "();\n"; })}};
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        const auto steps = ulsp::test::steps_of([&] { test::load(g, files); });
        const auto last = "app.ts -calls[resolved]-> all.ts:Icon" + std::to_string(n - 1) + "\n";
        EXPECT_EQ(test::reference_edges(g).find(last) != std::string::npos, found) << n;
        return steps;
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

TEST(BarrelSteps, AnExportOfEachImport) {
    const auto imports = [](const std::string& open, const std::string& close) {
        return [=](int n) {
            return each(n,
                        [&](const std::string& x) {
                            return "import " + open + x + close + " from './all';\n";
                        }) +
                   "export " + clause(n) + ";\n";
        };
    };
    grows_with_its_names(imports("{ ", " }"));
    grows_with_its_names(imports("", ""), false); // the default: it has no name there
}

TEST(BarrelSteps, AStatementForEachName) {
    grows_with_its_names([](int n) {
        return each(n, [](const auto& x) { return "export { " + x + " } from './all';\n"; });
    });
}

TEST(BarrelSteps, AStatementForAllNames) {
    grows_with_its_names([](int n) { return "export " + clause(n) + " from './all';\n"; });
    grows_with_its_names([](int n) {
        return "import " + clause(n) + " from './all';\nexport " + clause(n) + ";\n";
    });
}

// Whichever of the files has the name, each of those before it is asked: once.
TEST(BarrelSteps, AStatementForEachOfManyFiles) {
    constexpr int names = 20;
    const auto cost = [](int n) {
        Files files{{"all.ts", each(names, [](const std::string& x) {
                         return "export function " + x + "() {}\n";
                     })}};
        auto& index = files["index.ts"];
        for (int i = 0; i < n; ++i) {
            const auto module = "m" + std::to_string(i);
            files[module + ".ts"] = "export const " + module + " = 1;\n";
            index += "export * from './" + module + "';\n";
        }
        index += "export * from './all';\n";
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, files);
        const auto steps = ulsp::test::steps_of([&] {
            test::feed(g, "app.ts",
                       "import " + clause(names) + " from './index';\n" +
                           each(names, [](const std::string& x) { return x + "();\n"; }));
            (void)g.settle();
        });
        EXPECT_NE(test::reference_edges(g).find("app.ts -calls[resolved]-> all.ts:Icon" +
                                                std::to_string(names - 1) + "\n"),
                  std::string::npos)
            << n;
        return steps;
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

TEST(BarrelSteps, AChainOfLuaModulesThatReturnTheNext) {
    constexpr int names = 20;
    const auto cost = [](int n) {
        const auto module = [](int i) { return "m" + std::to_string(i); };
        const auto last = module(n) + ".lua";
        Files files{{last, "local Kit = {}\n" + each(names, [](const std::string& x) {
                               return "function Kit." + x + "() end\n";
                           }) + "return Kit\n"}};
        for (int i = 0; i < n; ++i) {
            files[module(i) + ".lua"] = "return require('" + module(i + 1) + "')\n";
        }
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, files);
        const auto steps = ulsp::test::steps_of([&] {
            test::feed(g, "main.lua",
                       "local Kit = require('m0')\n" +
                           each(names, [](const std::string& x) { return "Kit." + x + "()\n"; }));
            (void)g.settle();
        });
        EXPECT_NE(test::reference_edges(g).find("main.lua -calls[resolved]-> " + last +
                                                ":Kit.Icon" + std::to_string(names - 1) + "\n"),
                  std::string::npos)
            << n;
        return steps;
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

} // namespace
