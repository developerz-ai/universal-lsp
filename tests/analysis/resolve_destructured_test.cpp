// `const { load } = deps`, `{ load: x }`: the key is a member of the object that is taken apart
// or made, and the name it binds has the member's type. Without a known type the key is
// nothing's: no guess by its name.
#include "edge_cases.hpp"
#include "override_edges.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class Destructured : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Destructured, KeysAreMembers) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase ts(const char* what, const std::string& text, const std::string& to = "deps.ts:Deps.load",
            const std::string& expected = "certain", const std::string& in = "use.ts") {
    return {
        what,
        {{"store.ts", "export class Store { find(id: string) { return id; } }\n"},
         {"deps.ts", "import { Store } from './store';\n"
                     "export interface Deps { load: (id: string) => number; store: Store;\n"
                     "  base: { url: string }; stores: Store[]; save(id: string): void }\n"
                     "export function makeDeps(): Deps { throw 0; }\n"
                     "export const deps: Deps = makeDeps();\n"},
         {in, "import { makeDeps, type Deps } from './deps';\nimport { Store } from './store';\n" +
                  text}},
        in + ":run",
        to,
        expected};
}

const std::string kFind = "store.ts:Store.find";

INSTANTIATE_TEST_SUITE_P(
    Languages, Destructured,
    ::testing::Values(
        ts("outside every function", "export const { load: run } = makeDeps();\n"),
        ts("a parameter", "export function run({ load }: Deps) { return load('x'); }\n"),
        ts("an arrow's", "export const run = ({ load }: Deps) => load('x');\n"),
        ts("a component's", "export function run({ load }: Deps) { return <a href={load}/>; }\n",
           "deps.ts:Deps.load", "certain", "use.tsx"),
        ts("a variable", "export function run(d: Deps) { const { load } = d; load('x'); }\n"),
        ts("of a call", "export function run() { const { load } = makeDeps(); load('x'); }\n"),
        ts("under another name", "export function run({ load: get }: Deps) { get('x'); }\n"),
        ts("with a default", "export function run({ load = () => 1 }: Deps) { load('x'); }\n"),
        ts("with a default of its class",
           "interface Some { store?: Store }\n"
           "export function run({ store = new Store() }: Some) { store.find('x'); }\n",
           kFind),
        ts("with a list for a default",
           "interface Some { all?: Store[] }\n"
           "export function run({ all: [s] = [] }: Some) { s.find('x'); }\n",
           kFind),
        // It may be either, `Own` as much as the `Store`: `find` is certain of neither. By its
        // name alone it is guessed to be the one of the file.
        ts("with a default of another class",
           "class Own { find(id: string) {} }\n"
           "export function run({ store = new Own() }: Deps) { store.find('x'); }\n",
           "use.ts:Own.find", "candidate"),
        ts("under another name, with such a default",
           "class Own { find(id: string) {} }\n"
           "export function run({ store: s = new Own() }: Deps) { s.find('x'); }\n",
           kFind, "candidate"),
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

// `const { load } = api`: what `api.load` is, of what another file made.
EdgeCase imported(const char* what, const std::string& text, const std::string& to,
                  const std::string& expected = "certain") {
    return {what,
            {{"store.ts", "export class Store { find(id: string) { return id; } }\n"},
             {"api.ts", "import { Store } from './store';\n"
                        "export const kept = new Store();\n"
                        "export function load() {}\n"
                        "export class Repo { static make(): Store { throw 0; } }\n"},
             {"use.ts", "import * as api from './api';\nimport { Repo } from './api';\n"
                        "import outside from 'outside';\n" +
                            text}},
            "use.ts:run",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Imported, Destructured,
    ::testing::Values(
        imported("a function of a module",
                 "export function run() { const { load } = api; load(); }\n", "api.ts:load"),
        imported("what a value of a module holds",
                 "export function run() { const { kept } = api; kept.find('x'); }\n", kFind),
        imported("under another name",
                 "export function run() { const { kept: k } = api; k.find('x'); }\n", kFind),
        imported("a static of a class", "export function run() { const { make } = Repo; }\n",
                 "api.ts:Repo.make"),
        imported("nothing of a package", "export function run() { const { load } = outside; }\n",
                 "api.ts:load", "none"),
        imported("nothing of a global", "export function run() { const { load } = process; }\n",
                 "api.ts:load", "none"),
        imported("nothing of a parameter",
                 "export function run(api: any) { const { load } = api; }\n", "api.ts:load",
                 "none")));

// `const real: Deps = { size: 1, load }`: a key fills the member of the type it is written for.
class Filled : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Filled, AKeyIsAMemberOfWhatItsLiteralIsWrittenFor) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase filled(const char* what, const std::string& text, const std::string& in = "run",
                const std::string& to = "row.ts:Row.size",
                const std::string& expected = "certain") {
    return {what,
            {{"row.ts", "export interface Base { url: string }\n"
                        "export interface Row { size: number; base: Base; load(): void }\n"
                        "export function keep(row: Row, more: Row[]) {}\n"
                        "export class Shop { add(row: Partial<Row>) {} }\n"},
             {"use.ts", "import { keep, type Row, Shop } from './row';\n" + text}},
            "use.ts:" + in,
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    TypeScript, Filled,
    ::testing::Values(
        filled("a variable's", "export function run() { const r: Row = { size: 1 }; }\n"),
        filled("a shorthand", "export function run(size: number) { const r: Row = { size }; }\n"),
        filled("returned", "export function run(): Row { return { size: 1 }; }\n"),
        filled("an arrow's", "export const run = (): Row => ({ size: 1 });\n"),
        filled("given", "export function run() { keep({ size: 1 }, []); }\n"),
        filled("one of a list that is given",
               "export function run() { keep(null, [{ size: 1 }]); }\n"),
        filled("given to a method", "export function run(s: Shop) { s.add({ size: 1 }); }\n"),
        filled("satisfies", "export function run() { return { size: 1 } satisfies Row; }\n"),
        filled("some of it", "export function run() { const r: Partial<Row> = { size: 1 }; }\n"),
        filled("one of a list", "export function run() { const r: Row[] = [{ size: 1 }]; }\n"),
        filled("one below", "export function run(): Row { return { base: { url: '' } }; }\n", "run",
               "row.ts:Base.url"),
        filled("a method by its name",
               "export function run(load: () => void): Row { return { load }; }\n", "run",
               "row.ts:Row.load"),
        filled(
            "of the same file",
            "interface Own { size: number }\nexport function run(): Own { return { size: 1 }; }\n",
            "run", "use.ts:Own.size"),
        filled("not of a record of them",
               "export function run() { const r: Record<string, Row> = { size: null }; }\n", "run",
               "row.ts:Row.size", "none"),
        filled("not of a literal without a type", "export function run() { return { size: 1 }; }\n",
               "run", "row.ts:Row.size", "none")));

// The variable that a shorthand reads stays one: `{ size }` is both.
TEST(ShorthandKeys, AreTwoUses) {
    const auto found = test::edges_of(
        {{"row.ts", "export interface Row { size: number }\nexport const size = 1;\n"},
         {"use.ts", "import { size, type Row } from './row';\n"
                    "export function run(): Row { return { size }; }\n"}});
    EXPECT_NE(found.find("use.ts:run -reads[resolved]-> row.ts:size"), std::string::npos) << found;
    EXPECT_NE(found.find("use.ts:run -writes[resolved]-> row.ts:Row.size"), std::string::npos)
        << found;
}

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
               "candidate"),
        handed("of no type", "export const t = { stop(deps) { deps.store.find('x'); } };\n",
               "t.stop", "candidate")));

} // namespace
