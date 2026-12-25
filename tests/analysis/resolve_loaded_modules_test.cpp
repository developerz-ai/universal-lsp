// A module loaded where the code runs, `await import("./cmd")`: what is taken from it is
// imported as an `import` statement's names are, whichever way it is written.
#include "edge_cases.hpp"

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
              "candidate")));

} // namespace
