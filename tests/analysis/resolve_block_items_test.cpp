// A function or a class of TypeScript and JavaScript is seen in the block it is written in, and
// nowhere else: not in the callback beside it, not by an import, and there before what is outside.
#include "edge_cases.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class BlockItems : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(BlockItems, AreSeenInTheirBlock) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `text` is `use.ts`, which imports `make` and `Till` of `shop.ts`; what `run` in it leads to.
EdgeCase use(const char* what, const std::string& text, const std::string& to,
             const std::string& expected = "certain") {
    return {what,
            {{"shop.ts", "export function make() { return 1; }\n"
                         "export class Till { static open() {} }\n"},
             {"use.ts", "import { make, Till } from './shop';\n" + text}},
            "use.ts:run",
            to,
            expected};
}

const std::string kBeside =
    "suite('one', () => {\n  function make() { return 2; }\n  make();\n});\n";

const std::string kTwoFakes = "suite('one', () => {\n  class Fake { shut() {} }\n});\n"
                              "suite('two', () => {\n  class Base { shut() {} }\n"
                              "  class Fake extends Base {}\n";

INSTANTIATE_TEST_SUITE_P(
    TypeScript, BlockItems,
    ::testing::Values(
        use("the import, beside a callback that has its own",
            kBeside + "export function run() { return make(); }\n", "shop.ts:make"),
        use("not the callback's own", kBeside + "export function run() { return make(); }\n",
            "use.ts:make", "none"),
        use("in another callback",
            kBeside + "suite('two', () => {\n  function run() { return make(); }\n});\n",
            "shop.ts:make"),
        use("the callback's own, in it",
            "suite('one', () => {\n  const make = () => 2;\n"
            "  function run() { return make(); }\n});\n",
            "use.ts:make"),
        use("the nearest of two",
            "suite('one', () => {\n  function make() { return 2; }\n  suite('in it', () => {\n"
            "    class make {}\n    function run() { return new make(); }\n  });\n});\n",
            "use.ts:make"),
        use("of a class in a callback",
            "suite('one', () => {\n  class Base { count() {} }\n"
            "  class Till extends Base { open() {} }\n"
            "  function run() { new Till().count(); }\n});\n",
            "use.ts:Base.count"),
        // Of a class of a callback no type is told: what is made says that it is.
        use("of a class in a callback that has one of its own",
            "suite('one', () => {\n  class Base { open() {} }\n"
            "  class Till extends Base { static open() {} }\n"
            "  function run() { new Till().open(); }\n});\n",
            "use.ts:Base.open"),
        use("which is what its name has",
            "suite('one', () => {\n  class Base { open() {} }\n"
            "  class Till extends Base { static open() {} }\n"
            "  function run() { Till.open(); }\n});\n",
            "use.ts:Till.open"),
        use("a call on the callback's class",
            "suite('one', () => {\n  class Till { static make() {} }\n"
            "  function run() { Till.make(); }\n});\n",
            "use.ts:Till.make"),
        use("what the callback's class inherits, whatever the imported one has",
            "suite('one', () => {\n  class Base { static open() {} }\n"
            "  class Till extends Base {}\n  function run() { Till.open(); }\n});\n",
            "use.ts:Base.open"),
        use("a call on a function's class",
            "export function run() {\n  class Till { static make() {} }\n  Till.make();\n}\n",
            "use.ts:run.Till.make"),
        use("the imported class, beside it",
            "suite('one', () => {\n  class Till { static open() {} }\n});\n"
            "export function run() { Till.open(); }\n",
            "shop.ts:Till.open"),
        use("the class of another callback",
            "suite('one', () => {\n  class Till { open() {} }\n});\n"
            "suite('two', () => {\n  function run() { Till.open(); }\n});\n",
            "shop.ts:Till.open"),
        // Through a variable such a class is a guess (known-limits.md), of the right one.
        use("each callback's own class",
            "suite('one', () => {\n  class Fake { open() {} }\n});\n"
            "suite('two', () => {\n  class Fake { shut() {} }\n"
            "  function run(t: Fake) { t.shut(); }\n});\n",
            "use.ts:Fake.shut", "candidate"),
        use("what the class of a callback inherits, whatever the one beside it has",
            kTwoFakes + "  function run() { new Fake().shut(); }\n});\n", "use.ts:Base.shut"),
        use("nothing of the class of the callback beside it",
            kTwoFakes + "  function run() { new Fake().shut(); }\n});\n", "use.ts:Fake.shut",
            "none"),
        use("what a function's class inherits, whatever the file's has",
            "class Fake { static shut() {} }\nexport function run() {\n"
            "  class Base { static shut() {} }\n  class Fake extends Base {}\n"
            "  Fake.shut();\n}\n",
            "use.ts:run.Base.shut"),
        // An interface and an alias are no values: `Till` is what it is without them.
        use("the imported class, beside an interface of the function",
            "export function run() {\n  interface Till { size: number }\n  Till.open();\n}\n",
            "shop.ts:Till.open"),
        use("whatever that interface has",
            "export function run() {\n  interface Till { open(): void }\n  Till.open();\n}\n",
            "shop.ts:Till.open"),
        use("and not what it has",
            "export function run() {\n  interface Till { open(): void }\n  Till.open();\n}\n",
            "use.ts:run.Till.open", "none"),
        use("the imported class, beside an alias of the callback",
            "suite('one', () => {\n  type Till = { size: number };\n"
            "  function run() { Till.open(); }\n});\n",
            "shop.ts:Till.open"),
        use("the file's class, beside an interface of the function",
            "class Fake { static shut() {} }\nexport function run() {\n"
            "  interface Fake { shut(): void }\n  Fake.shut();\n}\n",
            "use.ts:Fake.shut"),
        use("and not the interface's",
            "class Fake { static shut() {} }\nexport function run() {\n"
            "  interface Fake { shut(): void }\n  Fake.shut();\n}\n",
            "use.ts:run.Fake.shut", "none"),
        use("what is made beside an interface of the function",
            "export function run() {\n  interface Till { size: number }\n  return new Till();\n}\n",
            "shop.ts:Till"),
        use("and not the interface",
            "export function run() {\n  interface Till { size: number }\n  return new Till();\n}\n",
            "use.ts:run.Till", "none"),
        use("what is made beside an alias of the callback",
            "suite('one', () => {\n  type Till = { size: number };\n"
            "  function run() { return new Till(); }\n});\n",
            "shop.ts:Till"),
        use("the file's class that is made, beside an interface of the function",
            "class Fake {}\nexport function run() {\n  interface Fake { size: number }\n"
            "  return new Fake();\n}\n",
            "use.ts:Fake"),
        use("what is called beside an alias",
            "export function run() {\n  type make = () => number;\n  return make();\n}\n",
            "shop.ts:make"),
        use("what is handed on beside an interface",
            "export function run() {\n  interface make { size: number }\n  return "
            "[1].map(make);\n}\n",
            "shop.ts:make"),
        // The variable's type is looked up by its name, which is the interface's here.
        use("no more than a guess at what has that name as a type, for what is made",
            "export function run() {\n  interface Till { open(): void }\n"
            "  const till = new Till();\n  till.open();\n}\n",
            "use.ts:run.Till.open", "candidate"),
        use("nor in a callback",
            "suite('one', () => {\n  interface Till { open(): void }\n"
            "  function run() { const till = new Till(); till.open(); }\n});\n",
            "use.ts:Till.open", "candidate"),
        use("nor of the file's class, where the interface is nearer",
            "class Fake { open() {} }\nsuite('one', () => {\n  interface Fake { open(): void }\n"
            "  function run() { const fake = new Fake(); fake.open(); }\n});\n",
            "use.ts:Fake.open", "candidate"),
        use("the interface's method, where a type is written",
            "export function run(x: unknown) {\n  interface Till { open(): void }\n"
            "  const till: Till = x;\n  till.open();\n}\n",
            "use.ts:run.Till.open"),
        use("the interface where a type is written",
            "export function run(x: unknown) {\n  interface Till { size: number }\n"
            "  const till: Till = x;\n  return till;\n}\n",
            "use.ts:run.Till"),
        // docs/analysis/known-limits.md: it is the imported class.
        use("a base, which is read as a type",
            "suite('one', () => {\n  interface Till { size: number }\n  class run extends Till {}\n"
            "});\n",
            "use.ts:Till"),
        use("the interface that declares what a constant of its name makes",
            "interface Row { size: number }\ndeclare const Row: { new (): Row };\n"
            "export function run() { return new Row(); }\n",
            "use.ts:Row"),
        use("the block of a function",
            "export function run() {\n  { function make() { return 2; } }\n  return make();\n}\n",
            "shop.ts:make"),
        use("a `const` of a block",
            "export function run(n) {\n  if (n) { const make = () => 2; make(); }\n"
            "  return make();\n}\n",
            "shop.ts:make"),
        use("which is what is called in it",
            "export function run(n) {\n  if (n) { const make = () => 2; make(); }\n"
            "  return make();\n}\n",
            "use.ts:run.make"),
        use("a `let` of a block, and a named function",
            "export function run(n) {\n  if (n) { let make = function make() { return 2; }; }\n"
            "  return make();\n}\n",
            "shop.ts:make"),
        use("which nobody outside of it calls",
            "export function run(n) {\n  if (n) { let make = function make() { return 2; }; }\n"
            "  return make();\n}\n",
            "use.ts:run.make", "none"),
        use("what a loop has",
            "export function run(n) {\n  for (const make = () => 2; n < 3; n++) {}\n"
            "  return make();\n}\n",
            "shop.ts:make"),
        use("what a case has",
            "export function run(n) {\n  switch (n) { case 1: const make = () => 2; }\n"
            "  return make();\n}\n",
            "shop.ts:make"),
        use("a block of the file",
            "if (Till) { const make = () => 2; }\n"
            "export function run() { return make(); }\n",
            "shop.ts:make"),
        use("a function in the block of the file",
            "if (Till) {\n  const make = () => 2;\n  function run() { return make(); }\n}\n",
            "use.ts:make"),
        use("a function that is handed over with a name",
            "later(function make() { return 2; });\nexport function run() { return make(); }\n",
            "shop.ts:make"),
        use("a `var` of a block is the function's",
            "export function run() {\n  if (Till) { var make = () => 2; }\n  return make();\n}\n",
            "use.ts:run.make"),
        use("what is assigned in a callback is the variable outside of it",
            "let load: () => number;\nbefore(() => { load = () => 2; });\n"
            "export function run() { return load(); }\n",
            "use.ts:load")));

const std::string kKit = "const kit: any = {};\nkit.make = () => 2;\n";

// `kit.make = () => 2` gives the file no `make`: a bare one is what it is without that.
INSTANTIATE_TEST_SUITE_P(
    GivenToAnObject, BlockItems,
    ::testing::Values(
        use("the import", kKit + "export function run() { return make(); }\n", "shop.ts:make"),
        use("not the object's", kKit + "export function run() { return make(); }\n", "use.ts:make",
            "none"),
        use("in the function that gives it",
            "export function run(kit: any) { kit.make = () => 2; return make(); }\n",
            "shop.ts:make"),
        use("in what is given", "const kit: any = {};\nkit.run = () => make();\n", "shop.ts:make"),
        use("beside the window's",
            "window.make = () => 2;\nexport function run() { return make(); }\n", "shop.ts:make"),
        use("beside a cast one's",
            "(window as any).make = () => 2;\nexport function run() { return make(); }\n",
            "shop.ts:make"),
        use("beside a prototype's",
            "Till.prototype.make = function () { return 2; };\n"
            "export function run() { return make(); }\n",
            "shop.ts:make"),
        use("the file's own, no guess",
            "function load() { return 1; }\nconst kit: any = {};\nkit.load = () => 2;\n"
            "export function run() { return load(); }\n",
            "use.ts:load"),
        use("the object's own, in itself",
            "const kit: any = {};\nkit.run = function run(n) { return n ? run(n - 1) : 0; };\n",
            "use.ts:run"),
        use("the variable's that has the same",
            "const kit: any = {};\nconst load = kit.load = () => 2;\n"
            "export function run() { return load(); }\n",
            "use.ts:load"),
        use("the import, beside a block's variable that has the same",
            "export function run(kit: any) {\n  if (kit) { const make = kit.make = () => 2; }\n"
            "  return make();\n}\n",
            "shop.ts:make"),
        use("the import, beside a variable of another name that has the same",
            "const kit: any = {};\nconst load = kit.make = () => 2;\n"
            "export function run() { return make(); }\n",
            "shop.ts:make"),
        use("nobody's, where the file has none",
            "const kit: any = {};\nkit.load = () => 2;\n"
            "export function run() { return load(); }\n",
            "use.ts:load", "none"),
        use("the window's, which is everybody's",
            "window.load = () => 2;\nexport function run() { return load(); }\n", "use.ts:load"),
        EdgeCase{"an import, of what is exported beside it",
                 {{"a.ts", "const kit: any = {};\nkit.make = () => 2;\n"
                           "export const make = (n: number) => n;\n"},
                  {"use.ts", "import { make } from './a';\n"
                             "export function run() { return make(1); }\n"}},
                 "use.ts:run",
                 "a.ts:make",
                 "certain"},
        EdgeCase{"javascript, an import of what the module is given",
                 {{"a.js", "function make() { return 1; }\n"
                           "exports.make = () => make() + 1;\n"},
                  {"use.js", "const { make } = require('./a');\n"
                             "function run() { return make(); }\n"}},
                 "use.js:run",
                 "a.js:make",
                 "certain"},
        EdgeCase{"javascript, what the module calls in an object that it hands on",
                 {{"a.js", "function make() { return 1; }\nmodule.exports = { make };\n"},
                  {"use.js", "const { make } = require('./a');\n"
                             "module.exports = { make() { return make() + 1; } };\n"}},
                 "use.js:make",
                 "a.js:make",
                 "certain"}));

/// `value` is that of `all` in `use.ts`, which imports `make`; what `run` in it leads to.
EdgeCase in_value(const char* what, const std::string& value, const std::string& to,
                  const std::string& expected = "certain") {
    return {what,
            {{"shop.ts", "export function make() { return 1; }\n"},
             {"use.ts", "import { make } from './shop';\nexport const all = " + value + ";\n"}},
            "use.ts:all.run",
            to,
            expected};
}

const std::string kList = "[\n  () => { function make() { return 2; } return make(); },\n"
                          "  () => { function run() { return make(); } },\n]";

// A value may hold several functions: what one declares, the one beside it does not see.
INSTANTIATE_TEST_SUITE_P(
    FunctionsOfOneValue, BlockItems,
    ::testing::Values(
        in_value("in a list, the import", kList, "shop.ts:make"),
        in_value("in a list, not the one beside it", kList, "use.ts:all.make", "none"),
        in_value("in a list, its own",
                 "[\n  () => { function make() { return 2; } function run() { return make(); } },\n"
                 "  () => { function make() { return 3; } },\n]",
                 "use.ts:all.make"),
        in_value("in an object",
                 "wrap({ 'a-b': () => { function make() { return 2; } },\n"
                 "  'c-d': () => { function run() { return make(); } } })",
                 "shop.ts:make"),
        in_value("in a chain of calls",
                 "load().then(() => { function make() { return 2; } })\n"
                 "  .then(() => { function run() { return make(); } })",
                 "shop.ts:make")));

INSTANTIATE_TEST_SUITE_P(
    Languages, BlockItems,
    ::testing::Values(EdgeCase{"tsx",
                               {{"shop.ts", "export function make() { return 1; }\n"},
                                {"use.tsx", "import { make } from './shop';\n" + kBeside +
                                                "export const run = () => <p>{make()}</p>;\n"}},
                               "use.tsx:run",
                               "shop.ts:make",
                               "certain"},
                      EdgeCase{"javascript",
                               {{"shop.js", "export function make() { return 1; }\n"},
                                {"use.js", "import { make } from './shop';\n" + kBeside +
                                               "export function run() { return make(); }\n"}},
                               "use.js:run",
                               "shop.js:make",
                               "certain"},
                      EdgeCase{"javascript, a `const` of a block",
                               {{"shop.js", "export function make() { return 1; }\n"},
                                {"use.js", "import { make } from './shop';\n"
                                           "export function run(n) {\n"
                                           "  if (n) { const make = async () => 2; }\n"
                                           "  return make();\n}\n"}},
                               "use.js:run",
                               "shop.js:make",
                               "certain"},
                      EdgeCase{"javascript, where a function of a block is the script's",
                               {{"a.js", "if (!window.trim) { function trim() {} }\n"
                                         "function run() { trim(); }\n"}},
                               "a.js:run",
                               "a.js:trim",
                               "certain"},
                      EdgeCase{"javascript, what a wrapper around the file hands on",
                               {{"a.js", "(function () {\n  function make() { return 1; }\n"
                                         "  module.exports = { make: make };\n})();\n"},
                                {"use.js", "const { make } = require('./a');\n"
                                           "function run() { return make(); }\n"}},
                               "use.js:run",
                               "a.js:make",
                               "certain"}));

// Nobody imports it, and what a namespace or `declare global` declares is no block's.
INSTANTIATE_TEST_SUITE_P(
    OtherFiles, BlockItems,
    ::testing::Values(
        EdgeCase{
            "an import of a callback's",
            {{"a.ts", "export const all = 1;\n" + kBeside},
             {"use.ts", "import { make } from './a';\nexport function run() { return make(); }\n"}},
            "use.ts:run",
            "a.ts:make",
            "none"},
        EdgeCase{"a namespace",
                 {{"a.ts", "export namespace shop { export function make() { return 1; } }\n"},
                  {"use.ts", "import { shop } from './a';\n"
                             "export function run() { return shop.make(); }\n"}},
                 "use.ts:run",
                 "a.ts:shop.make",
                 "certain"},
        EdgeCase{"what a value may hand on, a guess",
                 {{"a.ts", "export const useTill = define('till', () => {\n"
                           "  function add() { return 1; }\n  return { add };\n"
                           "}, { persist: () => true });\n"},
                  {"use.ts", "export function run(till) { return till.add(); }\n"}},
                 "use.ts:run",
                 "a.ts:useTill.add",
                 "candidate"},
        EdgeCase{"a global",
                 {{"a.ts", "export {};\ndeclare global { function make(): number }\n"},
                  {"use.ts", "export function run() { return make(); }\n"}},
                 "use.ts:run",
                 "a.ts:make",
                 "certain"}));

} // namespace
