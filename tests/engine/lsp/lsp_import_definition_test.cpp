// A jump from an import: the module's file, the name a module exports, the constructor that
// `new` runs. The index has no reference at the first two.
#include "lsp_navigation_fixture.hpp"

#include <map>
#include <string>

namespace ulsp::test {
namespace {

class LspImportDefinition : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "src/till.ts", "export class Till {\n"
                                     "  constructor(n: number) {}\n"
                                     "}\n"
                                     "export class Drawer extends Till {}\n"
                                     "export const make = () => 1, open = () => 2;\n"
                                     "export default function start() {}\n");
        spit(repo() / "src/barrel.ts", "export * from './till';\n"
                                       "export { default as begin } from './till';\n"
                                       "export * as tills from './till';\n");
        // The names of the modules and of what they export, elsewhere too.
        spit(repo() / "src/decoy.ts",
             "export const barrel = 1, till = 2;\nexport function make() {}\n");
        spit(repo() / "src/use.ts",
             "import start, { make as build, open } from './till';\n"
             "import { Drawer, begin, tills } from './barrel';\n"
             "import * as all from './till';\n"
             "import { readFile } from 'node:fs';\n"
             "export function make() {\n"
             "  build(); begin(); start(); readFile();\n"
             "  new Drawer(3); new all.Till(1);\n"
             "  return [all, tills, { open: 1 }, import('./till'), require('./barrel')];\n"
             "}\n");
        // What other modules have, and what definitions of this workspace are called as well.
        spit(repo() / "src/names.ts", "export function readFile() {}\nexport function load() {}\n"
                                      "export function lost() {}\nexport class Server {}\n");
        spit(repo() / "types/bun.d.ts",
             "declare module \"bun\" {\n  class Server {}\n  class Host {}\n}\n");
        // Each has a `Host` too, which is not its default.
        const std::string both = "  class Server {}\n  class Host {}\n";
        for (const auto& [module, body] : std::map<std::string, std::string>{
                 {"listed", both + "  export { Host as Other, Server as default };\n"},
                 {"said", "  export default class Server {}\n  class Host {}\n"},
                 {"named", both + "  export default Server;\n"},
                 {"whole", both + "  export = Server;\n"},
                 {"none", both},
                 {"onward", both + "  export { default } from 'elsewhere';\n"}}) {
            spit(repo() / ("types/" + module + ".d.ts"),
                 "declare module \"" + module + "\" {\n" + body + "}\n");
            spit(repo() / ("src/by_" + module + ".ts"),
                 "import Host from '" + module + "';\nexport let host: Host;\n");
        }
        spit(repo() / "types/members.d.ts",
             "declare module \"members\" {\n  class Server { static run(): void }\n"
             "  class Host { static run(): void }\n  function run(): void;\n"
             "  export default Server;\n}\n"
             "declare module \"typed\" {\n  interface Tool { cut(): void }\n  const tool: Tool;\n"
             "  function cut(): void;\n  export default tool;\n}\n");
        spit(repo() / "src/members.ts", "import Host from 'members';\n"
                                        "import { Host as Other } from 'members';\n"
                                        "import * as all from 'members';\n"
                                        "import knife from 'typed';\n"
                                        "export function a() { Host.run(); }\n"
                                        "export function b() { Other.run(); }\n"
                                        "export function c() { all.run(); }\n"
                                        "export function d() { knife.cut(); }\n");
        spit(repo() / "src/handed.ts", "export { load } from 'loader';\n"
                                       "export { Server, Server as Host } from 'bun';\n");
        spit(repo() / "src/bar.ts", "import { Server, Host } from './handed';\n"
                                    "import { Server as Own } from 'bun';\n"
                                    "export function bar(a: Server, b: Host, c: Own) {}\n");
        spit(repo() / "src/far.ts", "import { readFile } from 'node:fs';\n"
                                    "import * as fs from 'node:fs';\n"
                                    "import { load } from './handed';\n"
                                    "import { lost } from './till';\n"
                                    "import { Server } from 'bun';\n"
                                    "export function far(server: Server) {\n"
                                    "  readFile(); fs.readFile(); load(); lost();\n"
                                    "}\n"
                                    "export function near(fs: Disk) { fs.readFile(); }\n");
        spit(repo() / "src/given.ts", "export function run(require: Load) {\n"
                                      "  require('./till');\n"
                                      "}\n"
                                      "export function make() {\n"
                                      "  const require = run;\n"
                                      "  require('./till');\n"
                                      "}\n"
                                      "export function real() { require('./till'); }\n"
                                      "export const lazy = import(/* 'a' */ './till');\n");
        std::string chain = "export class C0 {\n  constructor(n: number) {}\n}\n";
        for (int i = 1; i <= 12; ++i) {
            chain += "export class C" + std::to_string(i) + " extends C" + std::to_string(i - 1) +
                     " {}\n";
        }
        chain += "class A extends B {}\nclass B extends A {}\n"
                 "export const made = [new C12(1), new A()];\n";
        spit(repo() / "src/chain.ts", chain);
        LspNavigation::SetUp();
        open(uri("src/use.ts"), slurp(repo() / "src/use.ts"), "typescript");
        for (const std::string file :
             {"barrel", "far", "given", "chain", "bar", "by_listed", "by_said", "by_named",
              "by_whole", "by_none", "by_onward", "members"}) {
            open(uri("src/" + file + ".ts"), slurp(repo() / ("src/" + file + ".ts")), "typescript");
        }
    }

    /// Where a jump from `word`, the `nth` of it on `line`, goes; `into` bytes behind its start.
    std::vector<Loc> jump(std::uint32_t line, const std::string& word, int nth = 1,
                          std::size_t into = 0, const std::string& file = "src/use.ts") {
        std::istringstream lines(slurp(repo() / file));
        std::string text;
        for (std::uint32_t i = 0; i <= line; ++i) {
            std::getline(lines, text);
        }
        auto found = text.find(word);
        for (; nth > 1; --nth) {
            found = text.find(word, found + 1);
        }
        return locations(request("textDocument/definition",
                                 at(uri(file), line, static_cast<std::uint32_t>(found + into))));
    }
};

using Locs = std::vector<Loc>;

TEST_F(LspImportDefinition, AModuleIsItsFile) {
    const Locs till{{"src/till.ts", 0, 0}};
    EXPECT_EQ(jump(0, "'./till'"), till);
    EXPECT_EQ(jump(0, "'./till'", 1, 4), till); // on the word, and no `till` is meant
    EXPECT_EQ(jump(1, "'./barrel'", 1, 5), (Locs{{"src/barrel.ts", 0, 0}}));
    EXPECT_EQ(jump(7, "'./till'"), till);
    EXPECT_EQ(jump(7, "'./barrel'", 1, 4), (Locs{{"src/barrel.ts", 0, 0}}));
    EXPECT_EQ(jump(3, "'node:fs'", 1, 7), Locs{});
    EXPECT_EQ(jump(8, "'./till'", 1, 0, "src/given.ts"), till) << "behind a comment";
}

TEST_F(LspImportDefinition, AnImportedNameIsWhatTheModuleExports) {
    const Locs make{{"src/till.ts", 4, 13}};
    EXPECT_EQ(jump(0, "make"), make); // not the `make` of this file, nor the one of decoy.ts
    EXPECT_EQ(jump(0, "build"), make);
    EXPECT_EQ(jump(5, "build"), make);
    EXPECT_EQ(jump(0, "open"), (Locs{{"src/till.ts", 4, 29}}));
    const Locs start{{"src/till.ts", 5, 24}};
    EXPECT_EQ(jump(0, "start"), start);
    EXPECT_EQ(jump(5, "start"), start);
    EXPECT_EQ(jump(1, "begin"), start);
    EXPECT_EQ(jump(5, "begin"), start);
    EXPECT_EQ(jump(1, "begin", 1, 0, "src/barrel.ts"), start);
}

// A function that is called `require` loads no module.
TEST_F(LspImportDefinition, ARequireThatIsNoneOpensNoModule) {
    const Loc till{"src/till.ts", 0, 0};
    for (const std::uint32_t line : {1U, 5U}) {
        const auto found = jump(line, "'./till'", 1, 4, "src/given.ts");
        EXPECT_EQ(std::ranges::find(found, till), found.end()) << line;
    }
    EXPECT_EQ(jump(7, "'./till'", 1, 4, "src/given.ts"), Locs{till});
}

// What is imported from outside of the workspace is none of its definitions, however called.
TEST_F(LspImportDefinition, ANameOfAModuleFromOutsideIsNothingHere) {
    const std::string far = "src/far.ts";
    EXPECT_EQ(jump(0, "readFile", 1, 0, far), Locs{});
    EXPECT_EQ(jump(6, "readFile", 1, 0, far), Locs{});
    EXPECT_EQ(jump(6, "readFile", 2, 0, far), Locs{}); // `fs.readFile`
    EXPECT_EQ(jump(1, "fs", 1, 0, far), Locs{});       // the module, whole
    EXPECT_EQ(jump(2, "load", 1, 0, far), Locs{});     // handed on by a module that is here
    EXPECT_EQ(jump(6, "load", 1, 0, far), Locs{});
    // `declare module "bun"` says what that has.
    EXPECT_EQ(jump(4, "Server", 1, 0, far), (Locs{{"types/bun.d.ts", 1, 8}}));
    // Through a module that is here, and by the name it has there: `Host` is another class of it.
    const Locs server{{"types/bun.d.ts", 1, 8}};
    for (const std::string name : {"Server", "Host"}) {
        EXPECT_EQ(jump(0, name, 1, 0, "src/bar.ts"), server) << name;
        EXPECT_EQ(jump(2, name, 1, 0, "src/bar.ts"), server) << name;
    }
    EXPECT_EQ(jump(1, "Own", 1, 0, "src/bar.ts"), server);
    EXPECT_EQ(jump(2, "Own", 1, 0, "src/bar.ts"), server);
    // A module that is here and does not say it, and a value of the name: a guess, as before.
    EXPECT_EQ(jump(6, "lost", 1, 0, far), (Locs{{"src/names.ts", 2, 16}}));
    EXPECT_EQ(jump(8, "readFile", 1, 0, far), (Locs{{"src/names.ts", 0, 16}}));
}

// `import Host from "listed"` takes the default, whatever else of the module is called `Host`.
TEST_F(LspImportDefinition, ADefaultFromOutsideIsWhatTheModuleSaysItIs) {
    for (const auto& [module, column] : std::map<std::string, std::uint32_t>{
             {"listed", 8}, {"said", 23}, {"named", 8}, {"whole", 8}}) {
        const Locs server{{"types/" + module + ".d.ts", 1, column}};
        EXPECT_EQ(jump(0, "Host", 1, 0, "src/by_" + module + ".ts"), server) << module;
        EXPECT_EQ(jump(1, "Host", 1, 0, "src/by_" + module + ".ts"), server) << module;
    }
    // It says none, or one of a module that is not here.
    for (const std::string module : {"none", "onward"}) {
        EXPECT_EQ(jump(0, "Host", 1, 0, "src/by_" + module + ".ts"), Locs{}) << module;
        EXPECT_EQ(jump(1, "Host", 1, 0, "src/by_" + module + ".ts"), Locs{}) << module;
    }
}

// `run` is a member of each class there, and a function of the module.
TEST_F(LspImportDefinition, AMemberOfWhatIsFromOutsideIsItsOwn) {
    const std::string file = "src/members.ts";
    const std::string there = "types/members.d.ts";
    EXPECT_EQ(jump(4, "run", 1, 0, file), (Locs{{there, 1, 24}})) << "Host, the default: Server";
    EXPECT_EQ(jump(5, "run", 1, 0, file), (Locs{{there, 2, 22}})) << "Other: Host";
    EXPECT_EQ(jump(6, "run", 1, 0, file), (Locs{{there, 3, 11}})) << "the module, whole";
    EXPECT_EQ(jump(7, "cut", 1, 0, file), (Locs{{there, 7, 19}})) << "of the type of the value";
}

TEST_F(LspImportDefinition, ANameForAModuleIsItsFile) {
    const Locs till{{"src/till.ts", 0, 0}};
    EXPECT_EQ(jump(2, "all"), till);
    EXPECT_EQ(jump(6, "all"), till);
    EXPECT_EQ(jump(7, "all"), till);
    EXPECT_EQ(jump(7, "tills"), till);
    EXPECT_EQ(jump(2, "tills", 1, 0, "src/barrel.ts"), till);
}

TEST_F(LspImportDefinition, AnInstanceIsOfAClassAndRunsItsConstructor) {
    // Drawer has none of its own: Till's runs.
    EXPECT_EQ(jump(6, "Drawer"), (Locs{{"src/till.ts", 1, 2}, {"src/till.ts", 3, 13}}));
    // `new all.Till()` as well.
    EXPECT_EQ(jump(6, "Till"), (Locs{{"src/till.ts", 0, 13}, {"src/till.ts", 1, 2}}));
    EXPECT_EQ(jump(1, "Drawer"), (Locs{{"src/till.ts", 3, 13}}));
    // The nearest constructor, however far above, and none of a class that extends itself.
    EXPECT_EQ(jump(17, "C12", 1, 0, "src/chain.ts"),
              (Locs{{"src/chain.ts", 1, 2}, {"src/chain.ts", 14, 13}}));
    EXPECT_EQ(jump(17, "A()", 1, 0, "src/chain.ts"), (Locs{{"src/chain.ts", 15, 6}}));
}

/// Two modules in one declaration, and in two whose names stand at the same places.
class LspSeveralRequires : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "src/purse.js", "export function openPurse() {}\n");
        spit(repo() / "src/coins.js", "export function mintCoin() {}\n");
        const std::string first = "const { openPurse } = require('./purse')";
        const std::string second =
            "{ mintCoin } = require('./coins');\nopenPurse();\nmintCoin();\n";
        spit(repo() / "src/apart.js", first + "; const " + second);
        spit(repo() / "src/together.js", first + ",       " + second);
        LspNavigation::SetUp();
        for (const std::string path : {"src/coins.js", "src/together.js"}) {
            open(uri(path), slurp(repo() / path), "javascript");
        }
    }
};

TEST_F(LspSeveralRequires, EachNameLeadsToItsModuleAndIsRenamedFromThere) {
    const std::vector<Loc> coin{{"src/coins.js", 0, 16}};
    EXPECT_EQ(locations(request("textDocument/definition", at(uri("src/together.js"), 2, 2))),
              coin);
    const auto renamed =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + uri("src/coins.js") +
                                           R"("},"position":)" + position(0, 18) +
                                           R"(,"newName":"strike"})");
    ASSERT_EQ(renamed.error(), 0) << renamed.message();
    const auto places = [&](const std::string& path) {
        std::vector<Loc> out;
        const auto edits = renamed.result().require("changes").field(uri(path));
        if (!edits.present()) {
            return out;
        }
        for (const auto& edit : edits.elements()) {
            const auto start = edit.require("range").require("start");
            out.emplace_back("", start.require("line").as_uint32(),
                             start.require("character").as_uint32());
        }
        std::ranges::sort(out);
        return out;
    };
    EXPECT_EQ(changed(renamed).size(), 3U) << dump(renamed);
    EXPECT_EQ(places("src/coins.js").size(), 1U) << dump(renamed);
    EXPECT_EQ(places("src/together.js"), (std::vector<Loc>{{"", 0, 50}, {"", 2, 0}}))
        << dump(renamed);
    EXPECT_EQ(places("src/apart.js"), places("src/together.js")) << dump(renamed);
}

} // namespace
} // namespace ulsp::test
