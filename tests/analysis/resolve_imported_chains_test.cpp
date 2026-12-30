// What a member of an imported value gives in turn: `repo.find().run()` where another file has
// `export const repo = new Repo()`. The file that imports the name does not know that it is an
// object: the one that writes it says so (ImportedValues, resolve/imported_values.hpp).
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class ImportedChains : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(ImportedChains, AreFollowedToTheirEnd) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// Two classes have a `run`: what no type tells is a guess.
const std::string kRepo = "export class Row { run(): void {} }\n"
                          "export class Other { run(): void {} }\n"
                          "export class Repo {\n"
                          "  row = new Row();\n"
                          "  rows: Row[] = [];\n"
                          "  find(): Row { return this.row; }\n"
                          "  async load(): Promise<Row> { return this.row; }\n"
                          "  self() { return this; }\n"
                          "  static make(): Repo { return new Repo(); }\n"
                          "}\n"
                          "export const repo = new Repo();\n"
                          "export const rows: Row[] = [];\n"
                          "export function open() { return new Repo(); }\n"
                          "export const typed: Repo = JSON.parse('');\n"
                          "export let given = new Repo();\n"
                          "export const unknown = globalThis.pick();\n"
                          "export const api = { find() { return new Row(); }, make: () => repo };\n"
                          "export interface Kit { find(): Other }\n"
                          "export const Kit = { find() { return new Row(); } };\n"
                          "export default repo;\n";

/// `body` of a function, in a file that `imports` from repo.ts or the files before it.
EdgeCase use(const char* what, const std::string& imports, const std::string& body,
             const std::string& expected = "certain") {
    return {what,
            {{"repo.ts", kRepo},
             {"made.ts", "import { Repo } from './repo';\nexport default new Repo();\n"},
             {"face.ts", "export { repo as store } from './repo';\n"
                         "export { default as made } from './made';\n"
                         "export * from './shop';\n"},
             {"shop.ts", "import { repo } from './repo';\n"
                         "export class Shop { repo = repo; first() { return repo.find(); } }\n"
                         "export const shop = new Shop();\n"
                         "export const first = repo.find();\n"},
             {"use.ts", imports + "export async function run() { " + body + " }\n"}},
            "use.ts:run",
            "repo.ts:Row.run",
            expected};
}

const std::string kNamed =
    "import { repo, rows, open, typed, given, unknown, api, Kit, Repo } from './repo';\n";

INSTANTIATE_TEST_SUITE_P(
    Members, ImportedChains,
    ::testing::Values(use("what a method gives", kNamed, "repo.find().run();"),
                      use("of a declared type", kNamed, "typed.find().run();"),
                      use("of a `let`, which keeps its type", kNamed, "given.find().run();"),
                      use("held by a variable", kNamed, "const row = repo.find(); row.run();"),
                      use("taken out of it", kNamed, "const { row } = repo; row.run();"),
                      use("behind a promise", kNamed, "(await repo.load()).run();"),
                      use("an element of a list", kNamed, "repo.rows[0].run();"),
                      use("each of a list", kNamed, "for (const row of repo.rows) row.run();"),
                      use("what a callback is given", kNamed, "repo.rows.map((row) => row.run());"),
                      use("what gives itself", kNamed, "repo.self().find().run();"),
                      use("of an object that is written out", kNamed, "api.find().run();"),
                      use("what a function in it gives", kNamed, "api.make().find().run();"),
                      use("a constant beside an interface", kNamed, "Kit.find().run();")));

// What holds the value here is the value.
INSTANTIATE_TEST_SUITE_P(
    OtherNames, ImportedChains,
    ::testing::Values(
        use("of the object", kNamed, "const own = repo; own.find().run();"),
        use("of its members", kNamed, "const own = repo; const { row } = own; row.run();"),
        use("of a class", kNamed, "const Own = Repo; new Own().find().run();"),
        use("of its static ones", kNamed, "const Own = Repo; Own.make().find().run();"),
        use("of a function", kNamed, "const own = open; own().find().run();"),
        use("in a field", kNamed + "class Desk { repo = repo; }\n",
            "new Desk().repo.find().run();"),
        use("an element of an imported list", kNamed, "rows[0].run();"),
        use("each of an imported list", kNamed, "for (const row of rows) row.run();"),
        use("what a callback of it is given", kNamed, "rows.forEach((row) => row.run());"),
        use("a variable that is given another", kNamed,
            "let own = repo as any; own = 1; own.find().run();", "candidate")));

INSTANTIATE_TEST_SUITE_P(
    Spellings, ImportedChains,
    ::testing::Values(
        use("another name", "import { repo as own } from './repo';\n", "own.find().run();"),
        use("the default, which is named", "import own from './repo';\n", "own.find().run();"),
        use("the default, which has no name", "import own from './made';\n", "own.find().run();"),
        use("taken as `default`", "import { default as own } from './made';\n",
            "own.find().run();"),
        use("handed on", "import { store } from './face';\n", "store.find().run();"),
        use("handed on without a name", "import { made } from './face';\n", "made.find().run();"),
        use("behind a star", "import { shop } from './face';\n", "shop.first().run();"),
        use("through two files", "import { shop } from './shop';\n", "shop.repo.find().run();"),
        use("what the other file calls on it", "import { shop } from './shop';\n",
            "shop.first().run();"),
        use("a value that is the end of a chain", "import { first } from './shop';\n",
            "first.run();"),
        use("through the module", "import * as db from './repo';\n", "db.repo.find().run();"),
        EdgeCase{"at the top of a file",
                 {{"repo.ts", kRepo}, {"use.ts", kNamed + "repo.find().run();\n"}},
                 "use.ts",
                 "repo.ts:Row.run",
                 "certain"}));

// Whose member it is has to be proven, at each step.
INSTANTIATE_TEST_SUITE_P(
    Untold, ImportedChains,
    ::testing::Values(
        use("a class is itself", kNamed, "Repo.make().find().run();"),
        use("a class has no method of its objects", kNamed, "Repo.find().run();", "candidate"),
        use("nor an object a static one", kNamed, "repo.make().find().run();", "candidate"),
        use("a value nobody can read", kNamed, "unknown.find().run();", "candidate"),
        use("a parameter of the name", kNamed, "[1].map((repo: any) => repo.find().run());",
            "candidate"),
        EdgeCase{"JavaScript: a constant",
                 {{"repo.js", "export class Row { run() {} }\nexport class Other { run() {} }\n"
                              "class Repo { find() { return new Row(); } }\n"
                              "export const repo = new Repo();\n"},
                  {"use.js", "import { repo } from './repo.js';\n"
                             "export function run() { repo.find().run(); }\n"}},
                 "use.js:run",
                 "repo.js:Row.run",
                 "certain"},
        EdgeCase{"JavaScript: a variable, which may be given another",
                 {{"repo.js", "export class Row { run() {} }\nexport class Other { run() {} }\n"
                              "class Repo { find() { return new Row(); } }\n"
                              "export let repo = new Repo();\n"},
                  {"use.js", "import { repo } from './repo.js';\n"
                             "export function run() { repo.find().run(); }\n"}},
                 "use.js:run",
                 "repo.js:Row.run",
                 "candidate"},
        EdgeCase{"two files that make each other's values",
                 {{"one.ts", "import { two } from './two';\nexport const one = two.next();\n"},
                  {"two.ts", "import { one } from './one';\nexport const two = one.next();\n"},
                  {"kinds.ts", "export class Row { run() {} }\nexport class Other { run() {} }\n"},
                  {"use.ts", "import { one } from './one';\n"
                             "export function run() { one.next().run(); }\n"}},
                 "use.ts:run",
                 "kinds.ts:Row.run",
                 "candidate"}));

} // namespace
