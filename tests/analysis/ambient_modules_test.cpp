// What a `.d.ts` declares: a script's names are every file's, those of a `declare module "bun" { }`
// an import's, and `import A = B.C` gives a namespace another name.
#include "edge_cases.hpp"
#include "support.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class AmbientModules : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(AmbientModules, AreWhatAnImportOfThemTakes) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kGlobals =
    "declare var Bun: typeof import(\"bun\");\ninterface Done { at: number }\n";
const std::string kServe = "declare module \"bun\" {\n  import { Till } from \"till\";\n"
                           "  function serve(o: ServeOptions): Server;\n"
                           "  interface Server { stop(): void }\n"
                           "  namespace Spawn { interface Readable { fd: number } }\n"
                           "  export import SpawnOptions = Spawn;\n"
                           "  function spawn(o: SpawnOptions.Readable): void;\n}\n";
const std::string kMore = "declare module \"bun\" {\n  interface ServeOptions { port: number }\n"
                          "  function stopAll(s: Server): void;\n}\n";
const std::string kOther = "declare module \"other\" {\n  interface Server { shut(): void }\n}\n";

EdgeCase bun(const char* what, const std::string& use, const std::string& from,
             const std::string& to, const std::string& expected = "certain") {
    return {what,
            {{"serve.d.ts", kServe}, {"more.d.ts", kMore}, {"other.d.ts", kOther}, {"use.ts", use}},
            from,
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Names, AmbientModules,
    ::testing::Values(
        EdgeCase{"a script that has the type of a module",
                 {{"globals.d.ts", kGlobals}, {"use.ts", "export function run(d: Done) {}\n"}},
                 "use.ts:run",
                 "globals.d.ts:Done",
                 "candidate"},
        bun("a type of another file's block of it", "", "serve.d.ts:bun.serve",
            "more.d.ts:bun.ServeOptions"),
        bun("and back", "", "more.d.ts:bun.stopAll", "serve.d.ts:bun.Server"),
        bun("no type of another module", "", "more.d.ts:bun.stopAll", "other.d.ts:other.Server",
            "none"),
        bun("a function that is imported",
            "import { serve } from \"bun\";\nexport function run() { serve({ port: 1 }); }\n",
            "use.ts:run", "serve.d.ts:bun.serve"),
        bun("under another name",
            "import { serve as open } from \"bun\";\nexport function run() { open(); }\n",
            "use.ts:run", "serve.d.ts:bun.serve"),
        bun("of the whole module",
            "import * as b from \"bun\";\nexport function run() { b.serve(); }\n", "use.ts:run",
            "serve.d.ts:bun.serve"),
        bun("a type that is imported",
            "import type { Server } from \"bun\";\nexport function run(s: Server) {}\n",
            "use.ts:run", "serve.d.ts:bun.Server"),
        bun("and what a value of it has",
            "import type { Server } from \"bun\";\nexport function run(s: Server) { s.stop(); }\n",
            "use.ts:run", "serve.d.ts:bun.Server.stop"),
        EdgeCase{
            "a member of a namespace that two files open",
            {{"serve.d.ts",
              "declare module \"bun\" {\n  namespace env { function get(): void }\n}\n"},
             {"more.d.ts",
              "declare module \"bun\" {\n  namespace env { function set(): void }\n}\n"},
             {"use.ts", "import { env } from \"bun\";\nexport function run() { env.set(); }\n"}},
            "use.ts:run",
            "more.d.ts:bun.env.set",
            "certain"},
        // Its default may be another one, whatever the import calls it.
        bun("a default that is called so, most likely",
            "import Server from \"bun\";\nexport function run(s: Server) {}\n", "use.ts:run",
            "serve.d.ts:bun.Server", "candidate"),
        bun("and what a value of that has",
            "import Server from \"bun\";\nexport function run(s: Server) { s.stop(); }\n",
            "use.ts:run", "serve.d.ts:bun.Server.stop", "candidate"),
        bun("nothing that is not imported", "export function run(s: Server) {}\n", "use.ts:run",
            "serve.d.ts:bun.Server", "none"),
        bun("nothing of another module",
            "import { Server } from \"other\";\nexport function run(s: Server) {}\n", "use.ts:run",
            "serve.d.ts:bun.Server", "none"),
        bun("a namespace under another name", "", "serve.d.ts:bun.spawn",
            "serve.d.ts:bun.Spawn.Readable"),
        bun("from another file",
            "import { Spawn } from \"bun\";\nexport function run(r: Spawn.Readable) {}\n",
            "use.ts:run", "serve.d.ts:bun.Spawn.Readable"),
        EdgeCase{
            "a namespace of the file",
            {{"a.ts", "namespace Outer { export namespace Inner { export function go() {} } }\n"
                      "import Short = Outer.Inner;\nexport function run() { Short.go(); }\n"}},
            "a.ts:run",
            "a.ts:Outer.Inner.go",
            "certain"},
        EdgeCase{"names that go round",
                 {{"a.ts", "import A = B;\nimport B = A;\nexport function run() { A.go(); }\n"
                           "function go() {}\n"}},
                 "a.ts:run",
                 "a.ts:go",
                 "none"}));

bool script(std::string_view text) {
    return test::extract("typescript", text).is_script();
}

TEST(AmbientModules, AFileThatImportsNothingItselfIsAScript) {
    EXPECT_TRUE(script(kGlobals));
    EXPECT_TRUE(script(kServe)) << "what the module imports is its own";
    EXPECT_TRUE(script("namespace N { export const a = 1; }\n"));
    EXPECT_TRUE(script("const load = () => import('./a');\n"));
    EXPECT_FALSE(script("import './a';\n" + kServe));
    EXPECT_FALSE(script("export const a = 1;\n"));
}

} // namespace
