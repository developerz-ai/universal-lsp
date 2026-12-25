// `const { load } = deps`: the key is a member of what is taken apart, and the name it binds has
// the member's type. Without a known type the key is nothing's: no guess by its name.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class Destructured : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Destructured, KeysAreMembers) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase ts(const char* what, const std::string& text, const std::string& to = "deps.ts:Deps.load",
            const std::string& expected = "certain", const std::string& in = "use.ts") {
    return {what,
            {{"store.ts", "export class Store { find(id: string) { return id; } }\n"},
             {"deps.ts", "import { Store } from './store';\n"
                         "export interface Deps { load: (id: string) => number; store: Store;\n"
                         "  base: { url: string }; stores: Store[]; save(id: string): void }\n"
                         "export function makeDeps(): Deps { throw 0; }\n"},
             {in, "import { makeDeps, type Deps } from './deps';\n" + text}},
            in + ":run",
            to,
            expected};
}

const std::string kFind = "store.ts:Store.find";

INSTANTIATE_TEST_SUITE_P(
    Languages, Destructured,
    ::testing::Values(
        ts("a parameter", "export function run({ load }: Deps) { return load('x'); }\n"),
        ts("an arrow's", "export const run = ({ load }: Deps) => load('x');\n"),
        ts("a component's", "export function run({ load }: Deps) { return <a href={load}/>; }\n",
           "deps.ts:Deps.load", "certain", "use.tsx"),
        ts("a variable", "export function run(d: Deps) { const { load } = d; load('x'); }\n"),
        ts("of a call", "export function run() { const { load } = makeDeps(); load('x'); }\n"),
        ts("under another name", "export function run({ load: get }: Deps) { get('x'); }\n"),
        ts("with a default", "export function run({ load = () => 1 }: Deps) { load('x'); }\n"),
        ts("a method", "export function run({ save }: Deps) { save('x'); }\n", "deps.ts:Deps.save"),
        ts("what the name holds", "export function run({ store }: Deps) { store.find('x'); }\n",
           kFind),
        ts("under another name, what it holds",
           "export function run(d: Deps) { const { store: s } = d; s.find('x'); }\n", kFind),
        ts("an element's", "export function run(d: Deps) { const [s] = d.stores; s.find('x'); }\n",
           kFind),
        ts("in a loop",
           "export function run(ds: Deps[]) { for (const { store } of ds) store.find('x'); }\n",
           kFind),
        ts("nothing of an unknown", "export function run({ load }: any) { return load('x'); }\n",
           "deps.ts:Deps.load", "none"),
        ts("nothing of another type",
           "interface Own { load: () => void }\nexport function run({ load }: Own) { load(); }\n",
           "deps.ts:Deps.load", "none"),
        ts("of what is not typed", "export function run(x) { const { load } = x; load('x'); }\n",
           "deps.ts:Deps.load", "none", "use.js"),
        EdgeCase{"javascript, by its doc comment",
                 {{"deps.js", "export class Deps { load() {} }\n"},
                  {"use.js", "import { Deps } from './deps';\n/** @param {Deps} deps */\n"
                             "export function run(deps) { const { load } = deps; load(); }\n"}},
                 "use.js:run",
                 "deps.js:Deps.load",
                 "certain"},
        EdgeCase{
            "a module's name is the import's",
            {{"api.js", "exports.load = function () {};\nexports.Tree = class { load() {} };\n"},
             {"use.js",
              "exports.run = function () { const { load } = require('./api'); load(); };\n"}},
            "use.js:run",
            "api.js:Tree.load",
            "none"}));

// `{ run(ctx) { ... } }` written for a type whose `run` takes a `Deps`: `ctx` is one.
class Handed : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Handed, AParameterHasTheTypeItsLiteralIsWrittenFor) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase handed(const char* what, const std::string& text, const std::string& in,
                const std::string& expected = "certain") {
    return {what,
            {{"store.ts", "export class Store { find(id: string) { return id; } }\n"},
             {"tool.ts", "import { Store } from './store';\n"
                         "export interface Deps { store: Store }\n"
                         "export interface Tool { run(name: string, deps: Deps): void;\n"
                         "  stop: (deps: Deps) => void; parts: Tool[] }\n"
                         "export function boot(tool: Tool) {}\n"},
             {"use.ts", "import { boot, type Deps, type Tool } from './tool';\n" + text}},
            "use.ts:" + in,
            kFind,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    TypeScript, Handed,
    ::testing::Values(
        handed("a method",
               "export const t: Tool = { run(name, deps) { deps.store.find(name); } };\n", "t.run"),
        handed("a function in a field",
               "export const t: Tool = { stop: (deps) => { deps.store.find('x'); } };\n", "t.stop"),
        handed("without parentheses",
               "export const t: Tool = { stop: deps => { deps.store.find('x'); } };\n", "t.stop"),
        handed("taken apart",
               "export const t: Tool = { stop: ({ store }) => { store.find('x'); } };\n", "t.stop"),
        handed("given to a function",
               "export function go() { boot({ stop(deps) { deps.store.find('x'); } }); }\n",
               "go.stop"),
        handed("one of a list",
               "export const t: Tool = { parts: [{ stop(deps) { deps.store.find('x'); } }] };\n",
               "t.stop"),
        handed("a type of the same file",
               "interface Own { go(deps: Deps): void }\n"
               "export const t: Own = { go(deps) { deps.store.find('x'); } };\n",
               "t.go"),
        handed("the wrong parameter",
               "export const t: Tool = { run(deps) { deps.store.find('x'); } };\n", "t.run",
               "none"),
        handed("of no type", "export const t = { stop(deps) { deps.store.find('x'); } };\n",
               "t.stop", "candidate")));

} // namespace
