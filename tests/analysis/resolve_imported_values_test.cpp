// A member of a value that another module made: `shared.get()` after
// `export const shared = new Store()`, whichever way the import is spelled. Certain when the
// value's type is proven where it is written, and only a candidate where a local hides the
// import or the value may be another one (module_names.cpp, held_member).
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
                 "candidate"},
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

TEST(ImportedNestedTypes, AQualifiedCallRequiresAProvenOwner) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"store.py", "class Outer:\n    class Inner:\n"
                                "        @staticmethod\n        def get(): pass\n"},
                   {"other.py", "class Other:\n    class Inner:\n"
                                "        @staticmethod\n        def get(): pass\n"},
                   {"use.py", "from store import Outer as Alias\n"
                              "def run():\n    Alias.Inner.get()\n"
                              "def shadowed(Alias):\n    Alias.Inner.get()\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("use.py:run -calls[resolved]-> store.py:Outer.Inner.get"),
              std::string::npos)
        << edges;
    EXPECT_EQ(edges.find("use.py:run -calls[resolved]-> other.py:Other.Inner.get"),
              std::string::npos)
        << edges;
    EXPECT_EQ(edges.find("use.py:shadowed -calls[resolved]"), std::string::npos) << edges;

    test::feed(g, "use.py",
               "from other import Other as Alias\n"
               "def run():\n    Alias.Inner.get()\n");
    g.settle();
    const auto retargeted = test::reference_edges(g);
    EXPECT_NE(retargeted.find("use.py:run -calls[resolved]-> other.py:Other.Inner.get"),
              std::string::npos)
        << retargeted;
    EXPECT_EQ(retargeted.find("use.py:run -calls[resolved]-> store.py:Outer.Inner.get"),
              std::string::npos)
        << retargeted;

    test::feed(g, "use.py",
               "from other import Other as Alias\n"
               "def run(Alias):\n    Alias.Inner.get()\n");
    g.settle();
    const auto shadowed = test::reference_edges(g);
    EXPECT_EQ(shadowed.find("use.py:run -calls[resolved]"), std::string::npos) << shadowed;
}

} // namespace
