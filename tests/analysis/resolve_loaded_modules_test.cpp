// A module loaded where the code runs, `await import("./cmd")`: what is taken from it is
// imported as an `import` statement's names are, whichever way it is written.
#include "edge_cases.hpp"
#include "project.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class LoadedModules : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(LoadedModules, GiveTheirNames) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kBoot = "export function boot(n) { return n; }\n"
                          "export const wrapped = wrap(boot);\n"
                          "export class Pool { drain() { return 1; } }\n"
                          "export function make() { return new Pool(); }\n";

EdgeCase loads(const char* what, const std::string& use, const std::string& from,
               const std::string& to = "boot", const std::string& expected = "certain") {
    return {
        what, {{"boot.ts", kBoot}, {"use.ts", use}}, "use.ts" + from, "boot.ts:" + to, expected};
}

INSTANTIATE_TEST_SUITE_P(
    TypeScript, LoadedModules,
    ::testing::Values(
        loads("a name", "const { boot } = await import('./boot');\nboot(1);\n", ""),
        loads("another name", "const { boot: b } = await import('./boot');\nb(1);\n", ""),
        loads("used in a function",
              "const { boot } = await import('./boot');\nfunction run() { boot(1); }\n", ":run"),
        loads("in a function",
              "async function run() { const { boot } = await import('./boot'); boot(1); }\n",
              ":run"),
        loads("the class", "const { Pool } = await import('./boot');\nnew Pool().drain();\n", "",
              "Pool.drain"),
        loads("the class, in a function",
              "async function run() { const { Pool } = await import('./boot');"
              " return new Pool().drain(); }\n",
              ":run", "Pool.drain"),
        loads("the module", "const m = await import('./boot');\nm.boot(1);\n", ""),
        loads("the module, by a chunk's name",
              "const m = await import(/* webpackChunkName: 'boot' */ './boot');\nm.boot(1);\n", ""),
        loads("the module, in a function",
              "async function run() { const m = await import('./boot'); m.boot(1); }\n", ":run"),
        loads("what the module makes",
              "async function run() { const m = await import('./boot'); m.make().drain(); }\n",
              ":run", "Pool.drain"),
        loads("kept in a variable",
              "let m;\nexport async function run() { m = await import('./boot'); m.boot(1); }\n",
              ":run"),
        loads("read at once", "export const f = (await import('./boot')).boot;\n", ":f"),
        loads("called at once",
              "async function run() { return (await import('./boot')).boot(1); }\n", ":run"),
        loads("a constant that is called",
              "async function run() { return (await import('./boot')).wrapped(1); }\n", ":run",
              "wrapped"),
        // A name of the function hides the module's.
        loads("a parameter of the name",
              "async function run(boot) { { const { boot: b } = await import('./other'); }"
              " boot(1); }\n",
              ":run", "boot", "none"),
        loads("a promise is no module",
              "async function run() { const m = import('./boot'); m.boot(1); }\n", ":run", "boot",
              "none")));

// A package's files name each other by the `imports` of its package.json; the nearest one above
// the file counts, and a name that is another package stays outside.
TEST(PackageImports, NameItsFiles) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"package.json", R"({"imports": {"#internal/*": "./wrong/*.ts"}})"},
                   {"wrong/clock.ts", "export const now = () => 2;\n"},
                   {"packages/core/package.json",
                    R"({"name": "@acme/core", "imports": {"#internal/*": "./src/internal/*.ts",
                        "#env": {"node": "./src/env.ts"}, "#dep": "lodash"}})"},
                   {"packages/core/src/internal/clock.ts", "export const now = () => 1;\n"},
                   {"packages/core/src/env.ts", "export const env = {};\n"},
                   {"packages/core/src/use.ts", "import { now } from '#internal/clock';\n"
                                                "import { env } from '#env';\n"
                                                "import { pick } from '#dep';\n"
                                                "export const run = () => pick(now(), env);\n"},
                   {"packages/core/src/pick.ts", "export const pick = () => 1;\n"}});
    const auto edges = test::reference_edges(g);
    const auto has = [&](std::string_view edge) { return edges.find(edge) != std::string::npos; };
    EXPECT_TRUE(has("packages/core/src/use.ts:run -calls[resolved]-> "
                    "packages/core/src/internal/clock.ts:now\n"))
        << edges;
    EXPECT_TRUE(
        has("packages/core/src/use.ts:run -reads[resolved]-> packages/core/src/env.ts:env\n"))
        << edges;
    EXPECT_FALSE(has("wrong/clock.ts") || has("pick.ts")) << edges;
}

} // namespace
