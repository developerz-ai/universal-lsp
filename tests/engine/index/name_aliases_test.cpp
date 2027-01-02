// A definition its file hands out by another name (NameUses::aliases): who imports it never
// writes its name, so no search for it finds them, and "none found in the indexed files" was
// said of functions the whole program starts from.
#include "engine/index/callers.hpp"
#include "index/named_files.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <ostream>

namespace ulsp::test {
namespace {

struct Alias {
    std::string test;
    std::string name; // "path:name"
    Files files;
    std::set<std::string> aliases; // "path:line" of the imports
};

std::ostream& operator<<(std::ostream& out, const Alias& c) {
    return out << c.test;
}

const std::vector<Alias>& aliases() {
    static const std::vector<Alias> kCases{
        {"DefaultFunction",
         "src/store.js:createStore",
         {{"src/store.js", "export default function createStore(n) {\n  return n;\n}\n"},
          {"src/boot.js", "import make from './store';\nexport const boot = () => make(1);\n"},
          {"src/named.js",
           "import { default as open } from './store';\nexport const go = () => open(1);\n"},
          {"src/run.js", "import './store';\n"}},
         {"src/boot.js:1", "src/named.js:1"}},
        {"DefaultClass",
         "src/till.ts:Till",
         {{"src/till.ts", "export default class Till {\n  n = 1;\n}\n"},
          {"src/use.ts", "import Drawer from './till';\nexport const d = () => new Drawer();\n"}},
         {"src/use.ts:1"}},
        {"DefaultByStatement",
         "src/store.js:createStore",
         {{"src/store.js", "const createStore = (n) => n;\n\nexport default createStore;\n"},
          {"src/boot.js", "import make from './store';\nexport const boot = () => make(1);\n"}},
         {"src/boot.js:1"}},
        {"DefaultWrapped",
         "src/view.js:View",
         {{"src/view.js", "function View() {\n  return 1;\n}\nexport default memo(View);\n"},
          {"src/app.js", "import Page from './view';\nexport const app = () => Page();\n"}},
         {"src/app.js:1"}},
        {"DefaultInAnObject",
         "src/api.ts:load",
         {{"src/api.ts", "function load() {\n  return 1;\n}\nexport default { get: load };\n"},
          {"src/app.ts", "import api from './api';\nexport const app = () => api.get();\n"}},
         {"src/app.ts:1"}},
        {"ExportedAsDefault",
         "src/store.js:createStore",
         {{"src/store.js",
           "function createStore(n) {\n  return n;\n}\nexport { createStore as default };\n"},
          {"src/index.js", "export { default as make } from './store';\n"}},
         {"src/index.js:1"}},
        {"Commonjs",
         "src/store.js:createStore",
         {{"src/store.js", "function createStore(n) {\n  return n;\n}\n"
                           "module.exports = exports = createStore;\n"},
          {"src/boot.js",
           "const make = require('./store');\nfunction boot() {\n  return make(1);\n}\n"}},
         {"src/boot.js:1"}},
        {"CommonjsExpression",
         "src/store.js:createStore",
         {{"src/store.js", "module.exports = function createStore(n) {\n  return n;\n};\n"},
          {"src/boot.js",
           "const make = require('./store');\nfunction boot() {\n  return make(1);\n}\n"}},
         {"src/boot.js:1"}},
        {"CommonjsWithoutAName",
         "src/store.js:exports",
         {{"src/store.js", "module.exports = (n) => {\n  const make = () => n;\n"
                           "  return make();\n};\n"},
          {"src/boot.js",
           "const make = require('./store');\nfunction boot() {\n  return make(1);\n}\n"}},
         {"src/boot.js:1"}},
        {"CommonjsWhereItIsLoaded",
         "src/store.js:createStore",
         {{"src/store.js",
           "module.exports = createStore;\nfunction createStore(n) {\n  return n;\n}\n"},
          {"src/boot.js", "function boot() {\n  return require('./store')(1);\n}\n"},
          {"src/app.ts", "declare const app: any;\napp.use(require('./store'));\n"},
          {"src/run.js", "require('./store');\n"},
          {"src/own.js", "function own(require) {\n  return require('./store')(1);\n}\n"}},
         {"src/boot.js:2", "src/app.ts:2"}},
        // Nobody takes what it gives, as with `import './store'`.
        {"LoadedForWhatItRuns",
         "src/store.js:createStore",
         {{"src/store.js",
           "module.exports = createStore;\nfunction createStore(n) {\n  return n;\n}\n"},
          {"src/run.js", "require('./store');\nif (1) require(`./store`);\n"
                         "try {\n  require('./store')\n} catch {}\nimport('./store');\n"
                         "async function late() {\n  await import('./store');\n}\n"},
          {"src/go.js", "const go = () => import('./store');\n"
                        "const now = async () => (await import('./store')).default(1);\n"
                        "module.exports.make = require('./store');\n"}},
         {"src/go.js:1", "src/go.js:2", "src/go.js:3"}},
        {"CommonjsMember",
         "src/store.js:createStore",
         {{"src/store.js",
           "function createStore(n) {\n  return n;\n}\nmodule.exports = { open: createStore };\n"},
          {"src/boot.js",
           "const { open } = require('./store');\nfunction boot() {\n  return open(1);\n}\n"},
          {"src/other.js", "const { shut } = require('./store');\nshut();\n"}},
         {"src/boot.js:1"}},
        {"TypescriptExportEquals",
         "src/store.ts:createStore",
         {{"src/store.ts",
           "function createStore(n: number) {\n  return n;\n}\nexport = createStore;\n"},
          {"src/boot.ts",
           "import make = require('./store');\nexport const boot = () => make(1);\n"}},
         {"src/boot.ts:1"}},
        {"LuaReturn",
         "src/store.lua:create",
         {{"src/store.lua", "local function create(n)\n  return n\nend\n\nreturn create\n"},
          {"src/boot.lua",
           "local make = require(\"src.store\")\nfunction boot()\n  return make(1)\nend\n"}},
         {"src/boot.lua:1"}},
        {"LuaField",
         "src/store.lua:create",
         {{"src/store.lua", "local M = {}\nlocal function create(n)\n  return n\nend\n"
                            "M.open = create\nreturn M\n"},
          {"src/boot.lua",
           "local store = require(\"src.store\")\nfunction boot()\n  return store.open(1)\nend\n"}},
         {"src/boot.lua:1"}},
        {"LuaLoadedForWhatItRuns",
         "src/store.lua:create",
         {{"src/store.lua", "local function create(n)\n  return n\nend\n\nreturn create\n"},
          {"src/run.lua", "require(\"src.store\")\nif arg then\n  require(\"src.store\")\nend\n"}},
         {}},
        // The importer writes the name: the text shows the use.
        {"OwnName",
         "src/store.js:createStore",
         {{"src/store.js",
           "function createStore(n) {\n  return n;\n}\nmodule.exports = { createStore };\n"},
          {"src/boot.js",
           "const store = require('./store');\nfunction boot() {\n  return 1;\n}\n"}},
         {}},
        {"NotExported",
         "src/store.js:helper",
         {{"src/store.js", "function helper(n) {\n  return n;\n}\n"
                           "export default function createStore() {\n  return helper(1);\n}\n"},
          {"src/boot.js", "import make from './store';\nexport const boot = () => make(1);\n"}},
         {}},
        // What it makes is handed out, not it.
        {"Called",
         "src/store.js:createStore",
         {{"src/store.js",
           "function createStore(n) {\n  return n;\n}\nexport default createStore(1);\n"},
          {"src/boot.js", "import store from './store';\nexport const boot = () => store;\n"}},
         {}},
    };
    return kCases;
}

class NameAliases : public NameUses, public testing::WithParamInterface<Alias> {};

TEST_P(NameAliases, AreTheImportsThatNameItOtherwise) {
    load(GetParam().files);
    const auto uses = scan(GetParam().name);
    std::set<std::string> found;
    for (const auto& use : uses.aliases) {
        found.insert(at(use.file, use.line));
    }
    EXPECT_EQ(found, GetParam().aliases);
    EXPECT_TRUE(uses.complete);
}

INSTANTIATE_TEST_SUITE_P(Languages, NameAliases, testing::ValuesIn(aliases()),
                         [](const auto& test) { return test.param.test; });

// Every other language spells the name where it gives a new one, and that is a use, proven by the
// whole name that it is taken by: an object's member is one of them.
TEST_F(NameUses, AScalaImportThatRenamesAnObjectsMemberIsAUse) {
    load({{"s/Till.scala", "package s\nobject Till { def openTill(): Int = 1 }\n"},
          {"t/Use.scala", "package t\nimport s.Till.{openTill => go}\n"
                          "object Use { def run(): Int = go() }\n"}});
    const auto uses = scan("openTill");
    ASSERT_EQ(uses.taken.size(), 1U);
    EXPECT_EQ(at(uses.taken[0].file, uses.taken[0].line), "t/Use.scala:2");
    EXPECT_TRUE(uses.unexplained.empty());
    EXPECT_TRUE(std::ranges::any_of(snap_->graph().in(node("openTill")), [&](const auto& e) {
        return e.kind == analysis::graph::EdgeKind::calls;
    })) << "`go()`";
}

// The buffer an editor holds is what is read, on both sides.
TEST_F(NameUses, AnAliasIsReadFromTheTextAFileHasNow) {
    load({{"src/store.js", "export function createStore(n) {\n  return n;\n}\n"},
          {"src/boot.js", "import './store';\n"}});
    const std::map<std::string, std::string, std::less<>> now{
        {"src/store.js", "export default function createStore(n) {\n  return n;\n}\n"},
        {"src/boot.js", "\nimport make from './store';\n"}};
    const auto uses = indexer::unexplained_uses(
        *snap_, node("createStore"), {.root = repo(), .buffer = [&](std::string_view path) {
                                          const auto it = now.find(path);
                                          return it == now.end() ? std::nullopt
                                                                 : std::optional(it->second);
                                      }});
    ASSERT_EQ(uses.aliases.size(), 1U);
    EXPECT_EQ(at(uses.aliases[0].file, uses.aliases[0].line), "src/boot.js:2");
    EXPECT_EQ(uses.aliases[0].code, "import make from './store';");
}

// `myapp.app` names an app.py: what stands before the dot ends in the same letters, and was taken
// for the name without an extension.
TEST_F(NameUses, AModuleBehindAPackageThatEndsInItsName) {
    for (const std::string package : {"myapp", "shop"}) {
        load({{package + "/app.py", "def run():\n    return 1\n"},
              {"other/box.py", "def run():\n    return 2\n"},
              {"use.py", "from " + package +
                             ".app import run as one\nfrom other.box import run as two\n\n\n"
                             "def main():\n    return one() + two()\n"}});
        const auto sites = indexer::alias_sites(*snap_, node(package + "/app.py:run"));
        ASSERT_EQ(sites.size(), 1U) << package;
        EXPECT_EQ(at(sites[0].file, sites[0].line), "use.py:6") << package;
        EXPECT_TRUE(sites[0].certain) << package;
    }
}

// What an import calls a file, and asked of many files at once what is said of each.
TEST(SpecNames, OneFileAndManyAtOnce) {
    struct Said {
        std::string spec;
        std::string path;
        bool names;
    };

    const std::vector<Said> all{{"./till", "till.ts", true},
                                {"./till.js", "a/till.ts", true},
                                {"./till", "a/till/index.ts", true},
                                {"./index", "a/till/index.ts", true},
                                {"a.b", "a/b.py", true},
                                {"a.b", "a/b/__init__.py", true},
                                {"a", "a/b/__init__.py", false},
                                {"crate::b", "b/mod.rs", true},
                                {"myapp.app", "myapp/app.py", true},
                                {"app.b", "app.py", true}, // `b` of it
                                {"./mytill", "till.ts", false},
                                {"./my-till", "till.ts", true},
                                {"./till-box", "a/till-box.ts", true},
                                {"./box", "a/till-box.ts", false},
                                {"./load.test", "load.test.ts", true},
                                {"", "till.ts", false},
                                {".", "index.ts", false},
                                {"./", ".ts", false}};
    for (const Said& said : all) {
        EXPECT_EQ(indexer::spec_names(said.spec, said.path), said.names)
            << said.spec << " " << said.path;
        indexer::CalledFiles many;
        EXPECT_TRUE(many.empty());
        bool any = false;
        for (const Said& other : all) {
            many.add(other.path);
            any = any || indexer::spec_names(said.spec, other.path);
        }
        EXPECT_FALSE(many.empty());
        EXPECT_EQ(many.named_by(said.spec), any) << said.spec;
    }
}

} // namespace
} // namespace ulsp::test
