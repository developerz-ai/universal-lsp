// A member of a value that another module made: `shared.get()` after
// `export const shared = new Store()`, whichever way the import is spelled. Certain when the
// value's type is proven where it is written, and only a candidate where a local hides the
// import or the value may be another one (module_names.cpp, held_member; imported_values.cpp).
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class ImportedValues : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(ImportedValues, GiveTheirMembers) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kStore = "export class Store { get(k) { return k; } }\n"
                           "export class Cache { get(k) { return k; } }\n"
                           "export const shared = new Store();\n"
                           "export let given = new Store();\n"
                           "export function give() { given = new Cache(); }\n"
                           "export const unknown = globalThis.pick();\n"
                           "export function make() { return new Store(); }\n";

/// `use`, in a file beside store.js, calls `get` of a Store.
EdgeCase js(const char* what, const std::string& use, const std::string& expected = "certain") {
    return {what,
            {{"store.js", kStore}, {"use.js", use}},
            "use.js:run",
            "store.js:Store.get",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    JavaScript, ImportedValues,
    ::testing::Values(
        js("imported by name",
           "import { shared } from './store.js';\nfunction run() { shared.get(1); }\n"),
        js("imported under another name",
           "import { shared as own } from './store.js';\nfunction run() { own.get(1); }\n"),
        js("through the module",
           "import * as api from './store.js';\nfunction run() { api.shared.get(1); }\n"),
        js("taken by require",
           "const { shared } = require('./store.js');\nfunction run() { shared.get(1); }\n"),
        js("through a required module",
           "const api = require('./store.js');\nfunction run() { api.shared.get(1); }\n"),
        js("required in the function",
           "function run() {\n  const { shared } = require('./store.js');\n  shared.get(1);\n}\n"),
        js("made from a class taken by require",
           "const { Store } = require('./store.js');\n"
           "function run() { const s = new Store(); s.get(1); }\n"),
        js("made from the class of a required module",
           "const api = require('./store.js');\n"
           "function run() { const s = new api.Store(); s.get(1); }\n"),
        js("returned by a function taken by require",
           "const { make } = require('./store.js');\n"
           "function run() { const s = make(); s.get(1); }\n"),
        EdgeCase{"imported as the default, which is named",
                 {{"store.js", kStore + "export default shared;\n"},
                  {"use.js", "import own from './store.js';\nfunction run() { own.get(1); }\n"}},
                 "use.js:run",
                 "store.js:Store.get",
                 "certain"},
        EdgeCase{"imported as the default, which has no name",
                 {{"store.js", kStore + "export default new Store();\n"},
                  {"use.js", "import own from './store.js';\nfunction run() { own.get(1); }\n"}},
                 "use.js:run",
                 "store.js:Store.get",
                 "certain"},
        js("a parameter of the name",
           "import { shared } from './store.js';\nfunction run(shared) { shared.get(1); }\n",
           "candidate"),
        js("a parameter called like the module",
           "import * as api from './store.js';\nfunction run(api) { api.shared.get(1); }\n",
           "candidate"),
        js("a local class of the name",
           "const { Store } = require('./store.js');\n"
           "function run(Store) { new Store().get(1); }\n",
           "candidate"),
        js("a variable that is given another",
           "import { given } from './store.js';\nfunction run() { given.get(1); }\n", "candidate"),
        js("a value nobody can read",
           "import { unknown } from './store.js';\nfunction run() { unknown.get(1); }\n",
           "candidate"),
        js("a require that is no import",
           "function run(require) {\n  const { Store } = require('./store.js');\n"
           "  new Store().get(1);\n}\n",
           "candidate")));

/// What store.js makes and hands on without a name, `call`ed in use.js: an edge to `to`.
EdgeCase made(const char* what, const std::string& store, const std::string& use,
              const std::string& to = "Store.get", const std::string& expected = "certain") {
    const std::string kinds =
        "class Base { put(k) { return k; } }\n"
        "class Store extends Base {\n  get(k) { return k; }\n  static get(k) { return k; }\n"
        "  static all() { return []; }\n  load = (k) => k;\n}\n"
        "class Cache { get(k) { return k; } put(k) { return k; } }\n";
    return {what,
            {{"store.js", kinds + store},
             {"face.js", "export { default as own, default } from './store.js';\n"},
             {"use.js", use}},
            "use.js:run",
            "store.js:" + to,
            expected};
}

const std::string kMade = "export default new Store({ size: 1 });\n";
const std::string kGiven = "module.exports = new Store();\n";

INSTANTIATE_TEST_SUITE_P(
    MadeWithoutAName, ImportedValues,
    ::testing::Values(
        made("under the name of its class", kMade,
             "import Store from './store.js';\nfunction run() { Store.get(1); }\n"),
        made("what its class inherits", kMade,
             "import Store from './store.js';\nfunction run() { Store.put(1); }\n", "Base.put"),
        made("a function in a field", kMade,
             "import own from './store.js';\nfunction run() { own.load(1); }\n", "Store.load"),
        made("taken as `default`", kMade,
             "import { default as own } from './store.js';\nfunction run() { own.get(1); }\n"),
        made("handed on under a name", kMade,
             "import { own } from './face.js';\nfunction run() { own.get(1); }\n"),
        made("handed on as the default", kMade,
             "import own from './face.js';\nfunction run() { own.get(1); }\n"),
        made("by CommonJS", kGiven,
             "const own = require('./store.js');\nfunction run() { own.get(1); }\n"),
        made("by CommonJS, under the name of its class", kGiven,
             "const Store = require('./store.js');\nfunction run() { Store.put(1); }\n",
             "Base.put"),
        made("by CommonJS, and imported", kGiven,
             "import own from './store.js';\nfunction run() { own.get(1); }\n"),
        made("what CommonJS adds to it", kGiven + "module.exports.open = function () {};\n",
             "const own = require('./store.js');\nfunction run() { own.open(); }\n", "open"),
        // The class's own is none of what is made: only a guess where nothing else has the name.
        made("a static of its class", kMade,
             "import Store from './store.js';\nfunction run() { Store.all(); }\n", "Store.all",
             "candidate"),
        made("the class itself", "export default Store;\n",
             "import own from './store.js';\nfunction run() { own.all(); }\n", "Store.all"),
        made("what the module exports beside it", kMade + "export function open() {}\n",
             "import own from './store.js';\nfunction run() { own.open(); }\n", "open",
             "candidate"),
        made("not what `require` gives", kMade + "export function all() {}\n",
             "const own = require('./store.js');\nfunction run() { own.all(); }\n", "all")));

/// `face` hands the function `make` of store.js on as its default.
EdgeCase by_default(const char* what, const std::string& face) {
    return {what,
            {{"store.js", "export function make() {}\nexport default make;\n"},
             {"face.js", face},
             {"use.js", "import own from './face.js';\nfunction run() { own(); }\n"}},
            "use.js:run",
            "store.js:make",
            "certain"};
}

/// The grammar of JavaScript has a word for `default` there, and that of TypeScript a name.
INSTANTIATE_TEST_SUITE_P(
    JavaScriptDefault, ImportedValues,
    ::testing::Values(by_default("in a clause of names", "export { make as default } from "
                                                         "'./store.js';\n"),
                      by_default("of the module's own names",
                                 "import { make } from './store.js';\nexport { make as default, "
                                 "make };\n"),
                      by_default("the other's default", "export { default } from './store.js';\n"),
                      by_default("the other's default before a name",
                                 "export { default, make as open } from './store.js';\n"),
                      by_default("the other's default behind a name",
                                 "export { make as open, default } from './store.js';\n")));

/// A module that hands on another as its default.
INSTANTIATE_TEST_SUITE_P(
    ModuleAsTheDefault, ImportedValues,
    ::testing::Values(EdgeCase{"JavaScript",
                               {{"store.js", "export function make() {}\n"},
                                {"face.js", "export * as default from './store.js';\n"},
                                {"use.js", "import own from './face.js';\n"
                                           "function run() { own.make(); }\n"}},
                               "use.js:run",
                               "store.js:make",
                               "certain"},
                      EdgeCase{"TypeScript",
                               {{"store.ts", "export function make(): void {}\n"},
                                {"face.ts", "export * as default from './store';\n"},
                                {"use.ts", "import own from './face';\n"
                                           "function run() { own.make(); }\n"}},
                               "use.ts:run",
                               "store.ts:make",
                               "certain"}));

/// A function of the module behind a parameter of the module's name.
INSTANTIATE_TEST_SUITE_P(
    HiddenModules, ImportedValues,
    ::testing::Values(
        EdgeCase{
            "JavaScript: the module's function",
            {{"store.js", kStore},
             {"use.js", "import * as api from './store.js';\nfunction run() { api.make(); }\n"}},
            "use.js:run",
            "store.js:make",
            "certain"},
        EdgeCase{
            "JavaScript: a parameter of the module's name",
            {{"store.js", kStore},
             {"use.js", "import * as api from './store.js';\nfunction run(api) { api.make(); }\n"}},
            "use.js:run",
            "store.js:make",
            "candidate"},
        EdgeCase{"JavaScript: a module loaded in the function",
                 {{"store.js", kStore},
                  {"use.js", "function run() {\n  const api = require('./store.js');\n"
                             "  api.make();\n}\n"}},
                 "use.js:run",
                 "store.js:make",
                 "certain"}));

INSTANTIATE_TEST_SUITE_P(
    TypeScript, ImportedValues,
    ::testing::Values(
        EdgeCase{"TypeScript: a declared type",
                 {{"store.ts", "export class Store { get(k: number) { return k; } }\n"
                               "export class Cache { get(k: number) { return k; } }\n"
                               "export const shared: Store = JSON.parse('');\n"},
                  {"use.ts", "import { shared } from './store';\n"
                             "function run() { shared.get(1); }\n"}},
                 "use.ts:run",
                 "store.ts:Store.get",
                 "certain"},
        EdgeCase{"TypeScript: a field of an instance",
                 {{"store.ts", "export class Store { get(k: number) { return k; } }\n"
                               "export class Cache { get(k: number) { return k; } }\n"
                               "export class App { store = new Store(); }\n"
                               "export const app = new App();\n"},
                  {"use.ts", "import { app } from './store';\n"
                             "function run() { app.store.get(1); }\n"}},
                 "use.ts:run",
                 "store.ts:Store.get",
                 "certain"},
        EdgeCase{"TypeScript: two modules that make each other's values",
                 {{"a.ts", "import { two } from './b';\nexport const one = new two();\n"},
                  {"b.ts", "import { one } from './a';\nexport const two = new one();\n"},
                  {"c.ts", "export class Store { get() {} }\nexport class Cache { get() {} }\n"},
                  {"use.ts", "import { one } from './a';\nfunction run() { one.get(); }\n"}},
                 "use.ts:run",
                 "c.ts:Store.get",
                 "candidate"}));

const std::string kPython = "class Store:\n    def get(self): pass\n\n\n"
                            "class Cache:\n    def get(self): pass\n\n\n"
                            "shared = Store()\ngiven = Store()\n\n\n"
                            "def give():\n    global given\n    given = Cache()\n";

EdgeCase python(const char* what, const std::string& use, const std::string& expected) {
    return {what,
            {{"store.py", kPython}, {"use.py", use}},
            "use.py:run",
            "store.py:Store.get",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Python, ImportedValues,
    ::testing::Values(
        python("Python: imported by name",
               "from store import shared\n\n\ndef run():\n    shared.get()\n", "certain"),
        python("Python: through the module",
               "import store\n\n\ndef run():\n    store.shared.get()\n", "certain"),
        python("Python: a parameter of the name",
               "from store import shared\n\n\ndef run(shared):\n    shared.get()\n", "candidate"),
        python("Python: a variable given another",
               "from store import given\n\n\ndef run():\n    given.get()\n", "candidate")));

/// `Kit` is an interface and a constant, `Said` a constant of its interface's type.
const std::string kKit = "export interface Kit { size: number; both(): void }\n"
                         "export const Kit = { run() {}, both() {}, load: () => 1 };\n"
                         "export interface Said { own(): void }\n"
                         "export const Said: Said = make({ own() {}, more() {} });\n"
                         "export interface Made { own(): void }\n"
                         "export const Made = make({ own() {}, more() {} });\n";
const std::string kOfKit = "import { Kit, Said, Made, Kit as Other } from './kit';\n"
                           "import * as kit from './kit';\n";

EdgeCase beside(const char* what, const std::string& use, const std::string& to) {
    return {
        what,
        {{"kit.ts", kKit}, {"use.ts", kOfKit + "export function run() { return " + use + "; }\n"}},
        "use.ts:run",
        "kit.ts:" + to,
        "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    BesideAnInterface, ImportedValues,
    ::testing::Values(beside("a constant and an interface", "Kit.run()", "Kit.run"),
                      beside("under another name", "Other.run()", "Kit.run"),
                      beside("both through the module", "kit.Kit.run()", "Kit.run"),
                      beside("a function it holds, given on", "[1].map(Kit.load)", "Kit.load"),
                      beside("one that a call makes", "Made.more()", "Made.more")));

/// What it is that has the one definition `caller` of use.ts calls for certain.
std::string holder(const graph::CodeGraph& g, std::string_view caller) {
    const auto& resolver = g.resolver();
    const auto file = resolver.find("use.ts");
    const auto& facts = resolver.surface(file.value());
    for (const auto& e : resolver.edges(*file)) {
        if (e.kind == graph::EdgeKind::calls && e.candidates == 0 && e.from_def != extract::kNone &&
            facts.str(facts.defs.name[e.from_def]) == caller && e.to.def != extract::kNone) {
            const auto& there = resolver.surface(e.to.file).defs;
            return std::string(extract::to_string(there.kind[there.parent[e.to.def]]));
        }
    }
    return "none";
}

// `new kit.Till()` makes one as `new Till()` does, and runs its constructor. What is made may as
// well be a value that something holds, which is read, and a function that is a constructor.
TEST(MadeThroughAModule, IsAClassOrAValueThatIsRead) {
    const std::string kit = "export class Till {}\nexport const Made = wrap(Till);\n"
                            "export class Desk {\n  model = Till;\n"
                            "  own() { return new this.model(); }\n}\n"
                            "export function Old() {}\n";
    const std::string use = "import * as kit from './kit';\n"
                            "function one() { return new kit.Till(1); }\n"
                            "function two() { return new kit.Made(); }\n"
                            "function three() { return new kit.Old(); }\n";
    for (const std::string end : {".ts", ".js", ".tsx"}) {
        SCOPED_TRACE(end);
        graph::CodeGraph g(parse::LanguageRegistry::builtin());
        test::load(g, {{"kit" + end, kit}, {"use" + end, use}});
        const auto found = test::reference_edges(g);
        const auto has = [&](const std::string& from, const std::string& edge,
                             const std::string& to) {
            return found.find(from + " -" + edge + "[resolved]-> kit" + end + ":" + to + "\n") !=
                   std::string::npos;
        };
        EXPECT_TRUE(has("use" + end + ":one", "instantiates", "Till")) << found;
        EXPECT_FALSE(has("use" + end + ":one", "reads", "Till")) << found;
        EXPECT_TRUE(has("use" + end + ":two", "reads", "Made")) << found;
        EXPECT_TRUE(has("use" + end + ":three", "instantiates", "Old")) << found;
        EXPECT_TRUE(has("kit" + end + ":Desk.own", "reads", "Desk.model")) << found;
    }
}

// `Kit.both()` is the constant's, `k.both()` of a `k: Kit` the interface's, and so is `Said.own()`.
TEST(ConstantBesideAnInterface, IsMeantWhereAValueStands) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, {{"kit.ts", kKit},
                   {"use.ts", kOfKit + "export function named() { Kit.both(); }\n"
                                       "export function through() { kit.Kit.both(); }\n"
                                       "export function typed(k: Kit) { k.both(); }\n"
                                       "export function said() { Said.own(); }\n"}});
    EXPECT_EQ(holder(g, "named"), "constant");
    EXPECT_EQ(holder(g, "through"), "constant");
    EXPECT_EQ(holder(g, "typed"), "interface");
    EXPECT_EQ(holder(g, "said"), "interface");
}

} // namespace
