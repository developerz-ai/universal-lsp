// A bare name its file neither declares nor imports: what one definition of it
// elsewhere in the workspace is worth, language by language
// (plugins' `receivers.unseen_names`).
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

using Files = std::map<std::string, std::string>;

/// How the edge from `from` (a path, or the start of one definition's id) to
/// `to` reads: "certain", "candidate" or "none".
std::string edge(const CodeGraph& g, const std::string& from, const std::string& to) {
    std::string found = "none";
    for (const auto& e : g.dump_edges()) {
        if (e.starts_with(from) && e.ends_with("-> " + to) &&
            e.find(" -contains[") == std::string::npos) {
            found = e.find("_candidate[") == std::string::npos ? "certain" : "candidate";
        }
    }
    return found;
}

std::string edge(const Files& files, const std::string& from, const std::string& to) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return edge(g, from, to);
}

TEST(UnseenNames, AModulesNameNeedsAnImport) {
    EXPECT_EQ(edge({{"a.py", "def helper(): pass\n"}, {"b.py", "def run(): helper()\n"}}, "b.py",
                   "a.py:helper"),
              "none");
    EXPECT_EQ(edge({{"a.py", "def helper(): pass\n"},
                    {"b.py", "from a import helper\ndef run(): helper()\n"}},
                   "b.py:run", "a.py:helper"),
              "certain");
    EXPECT_EQ(
        edge({{"a.py", "def helper(): pass\n"}, {"b.py", "from a import *\ndef run(): helper()\n"}},
             "b.py:run", "a.py:helper"),
        "certain");
    EXPECT_EQ(edge({{"a.py", "def print(x): pass\n"}, {"b.py", "def run(): print(1)\n"}}, "b.py",
                   "a.py:print"),
              "none")
        << "the builtin";
    EXPECT_EQ(edge({{"a/a.go", "package a\n\nvar prefix = 1\n\nfunc Help() {}\n"},
                    {"b/b.go", "package b\n\nfunc run() { Help() }\n"}},
                   "b/b.go", "a/a.go:Help"),
              "none");
    EXPECT_EQ(edge({{"a/a.go", "package a\n\nfunc Help() {}\n"},
                    {"a/b.go", "package a\n\nfunc run() { Help() }\n"}},
                   "a/b.go:run", "a/a.go:Help"),
              "certain");
    EXPECT_EQ(edge({{"src/a.rs", "pub fn helper() {}\n"}, {"src/b.rs", "fn run() { helper(); }\n"}},
                   "src/b.rs", "src/a.rs:helper"),
              "none");
}

// hono: `Event` is the DOM's, not the one another module exports.
TEST(UnseenNames, AnEcmaScriptModulesNameNeedsAnImportAScriptsDoesNot) {
    const std::string use = "export function on(e: Event) { return boot(e) }\n";
    const Files modules{{"types.ts", "export interface Event { a: string }\n"
                                     "export function boot(e: unknown) {}\n"},
                        {"socket.ts", use}};
    EXPECT_EQ(edge(modules, "socket.ts", "types.ts:Event"), "none");
    EXPECT_EQ(edge(modules, "socket.ts", "types.ts:boot"), "none");

    const Files script{
        {"globals.ts", "interface Event { a: string }\nfunction boot(e: unknown) {}\n"},
        {"socket.ts", use}};
    EXPECT_EQ(edge(script, "socket.ts", "globals.ts:Event"), "candidate");
    EXPECT_EQ(edge(script, "socket.ts", "globals.ts:boot"), "candidate");
}

TEST(UnseenNames, AFileTurningIntoAModuleTakesItsNamesBack) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    const std::string body = "function boot(e: unknown) {}\n";
    test::load(g, {{"globals.ts", body}, {"use.ts", "export function on() { boot(1) }\n"}});
    ASSERT_EQ(edge(g, "use.ts", "globals.ts:boot"), "candidate");
    test::feed(g, "globals.ts", "import \"./other\"\n" + body);
    g.settle();
    EXPECT_EQ(edge(g, "use.ts", "globals.ts:boot"), "none");
    test::feed(g, "globals.ts", body);
    g.settle();
    EXPECT_EQ(edge(g, "use.ts", "globals.ts:boot"), "candidate");
}

TEST(UnseenNames, ADeclaredGlobalIsSeenEverywhere) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    auto facts = test::extract("typescript", "export {}\nimport \"./x\"\ninterface Env { a: 1 }\n");
    facts.defs.visibility[test::find_def(facts, "Env")] = extract::Visibility::global;
    g.upsert("env.ts",
             resolve::in_memory(std::make_shared<const extract::FileFacts>(std::move(facts))));
    test::feed(g, "use.ts", "export function on(e: Env) {}\n");
    g.settle();
    EXPECT_EQ(edge(g, "use.ts:on", "env.ts:Env"), "certain");
}

TEST(UnseenNames, APackageIsSharedAcrossDirectories) {
    const std::string use = "package shop;\nclass B { A a; }\n";
    EXPECT_EQ(edge({{"main/shop/A.java", "package shop;\nclass A {}\n"}, {"test/shop/B.java", use}},
                   "test/shop/B.java", "main/shop/A.java:A"),
              "certain");
    EXPECT_EQ(
        edge({{"main/other/A.java", "package other;\nclass A {}\n"}, {"test/shop/B.java", use}},
             "test/shop/B.java", "main/other/A.java:A"),
        "none");
}

TEST(UnseenNames, CLinksFunctionsNotTypesAndNeverStatics) {
    const std::string use = "int run(void) { return help(1); }\n";
    EXPECT_EQ(
        edge({{"a.c", "int help(int n) { return n; }\n"}, {"b.c", use}}, "b.c:run", "a.c:help"),
        "certain");
    EXPECT_EQ(
        edge({{"a.c", "static int help(int n) { return n; }\n"}, {"b.c", use}}, "b.c", "a.c:help"),
        "none");
    EXPECT_EQ(edge({{"a.h", "static int help(int n) { return n; }\n"},
                    {"b.c", "#include \"a.h\"\n" + use}},
                   "b.c:run", "a.h:help"),
              "certain")
        << "a header's static function is its includer's";
    EXPECT_EQ(edge({{"a.c", "struct Point { int x; };\n"},
                    {"b.c", "int run(struct Point* p) { return 0; }\n"}},
                   "b.c:run", "a.c:Point"),
              "candidate");
    EXPECT_EQ(
        edge({{"a.cpp", "int help(int n) { return n; }\n"}, {"b.c", use}}, "b.c:run", "a.cpp:help"),
        "candidate")
        << "another language's symbol: only `extern \"C\"` would link";
}

/// neovim's `luaL_error`, whose one body here is a stub no program has: `<lauxlib.h>` declares it.
TEST(UnseenNames, AFunctionAHeaderNotHereMayDeclareIsNoProofInC) {
    const std::string stub = "int luaL_error(void *l, const char *fmt, ...) { return 0; }\n";
    const std::string use = "int run(void *l) { return luaL_error(l, \"no\"); }\n";
    const auto call = [&](const std::string& includes, const std::string& path = "tools/x.c") {
        return edge({{path, stub}, {"src/api.c", includes + use}}, "src/api.c:run",
                    path + ":luaL_error");
    };
    EXPECT_EQ(call("#include <lua.h>\n#include <lauxlib.h>\n"), "candidate");
    EXPECT_EQ(call("#include <stdio.h>\n"), "candidate");
    EXPECT_EQ(call(""), "certain") << "nothing else can have it";
    EXPECT_EQ(edge({{"tools/x.c", stub},
                    {"src/api.c", "int luaL_error(void *l, const char *fmt, ...);\n"
                                  "#include <lauxlib.h>\n" +
                                      use}},
                   "src/api.c:run", "src/api.c:luaL_error"),
              "certain")
        << "the file declares it";
    // What a header here declares, and one that is called as the file that has it: one the build
    // makes (neovim's `api/buffer.h.generated.h`), or one whose directory nobody told.
    EXPECT_EQ(edge({{"src/err.c", stub},
                    {"src/err.h", "int luaL_error(void *l, const char *fmt, ...);\n"},
                    {"src/api.c", "#include <lua.h>\n#include \"err.h\"\n" + use}},
                   "src/api.c:run", "src/err.h:luaL_error"),
              "certain");
    EXPECT_EQ(call("#include <lua.h>\n#include \"api/err.h.generated.h\"\n", "src/api/err.c"),
              "certain");
    EXPECT_EQ(call("#include <lua.h>\n#include \"api/err.h.generated.h\"\n", "src/err.c"),
              "candidate");
    EXPECT_EQ(call("#include <pthread.h>\n", "compat/pthread.c"), "candidate")
        << "the system has that one";
}

/// redis: `<hiredis.h>` is found in deps/hiredis by the build alone.
TEST(UnseenNames, AVendoredHeaderOfTheNameIncludedDeclaresItsFunctionsInC) {
    EXPECT_EQ(edge({{"deps/hiredis/hiredis.h", "int redisAppend(int c);\n"},
                    {"deps/hiredis/net.c", "int redisAppend(int c) { return c; }\n"},
                    {"src/cli.c", "#include <sys/types.h>\n#include <hiredis.h>\n"
                                  "int run(void) { return redisAppend(1); }\n"}},
                   "src/cli.c:run", "deps/hiredis/hiredis.h:redisAppend"),
              "certain");
}

/// jemalloc's `malloc_mutex_lock` in redis: a function of internal linkage, in a header that
/// only the build's include directories lead to.
TEST(UnseenNames, AVendoredHeadersStaticFunctionIsUsedInC) {
    for (const std::string dir : {"deps", "vendor", "third_party", "extern", "external", "libs"}) {
        const auto header = dir + "/lib/include/lib/pai.h";
        const auto own = dir + "/lib/src/pa.c";
        const std::string use = "#include \"lib/pai.h\"\nint run(int a) { return expand(a); }\n";
        const std::map<std::string, std::string> files{
            {header, "static inline int expand(int a) { return a + 1; }\n"},
            {own, use},
            {dir + "/other/src/x.c", use},
            {"src/main.c", use}};
        EXPECT_EQ(edge(files, own + ":run", header + ":expand"), "certain") << dir;
        // It may be the system's that others read.
        const auto* others = dir == "libs" ? "certain" : "candidate";
        EXPECT_EQ(edge(files, "src/main.c:run", header + ":expand"), others) << dir;
        EXPECT_EQ(edge(files, dir + "/other/src/x.c:run", header + ":expand"), others) << dir;
    }
}

TEST(UnseenNames, RubySharesTopLevelConstants) {
    const std::string shape = "class Shape\nend\n";
    EXPECT_EQ(edge({{"shape.rb", shape}, {"use.rb", "def run\n  Shape.new\nend\n"}}, "use.rb:run",
                   "shape.rb:Shape"),
              "certain");
    EXPECT_EQ(edge({{"geo.rb", "module Geo\n  class Shape\n  end\nend\n"},
                    {"use.rb", "def run\n  Shape.new\nend\n"}},
                   "use.rb:run", "geo.rb:Geo::Shape"),
              "candidate");
}

TEST(UnseenNames, PhpSeesOnlyWhatIsOutsideEveryNamespace) {
    const std::string help = "function help() {}\nclass Tool {}\n";
    const std::string use = "function run(Tool $t) { help(); }\n";
    const Files global{{"a.php", "<?php\n" + help}, {"b.php", "<?php\n" + use}};
    EXPECT_EQ(edge(global, "b.php:run", "a.php:help"), "certain");
    EXPECT_EQ(edge(global, "b.php:run", "a.php:Tool"), "certain");
    const Files from_namespace{{"a.php", "<?php\n" + help},
                               {"b.php", "<?php\nnamespace App;\n" + use}};
    const std::string run = "b.php:App";
    EXPECT_EQ(edge(from_namespace, run, "a.php:help"), "certain") << "functions fall back";
    EXPECT_EQ(edge(from_namespace, run, "a.php:Tool"), "none") << "classes do not";
    EXPECT_EQ(
        edge({{"a.php", "<?php\nnamespace Lib;\nfunction help() {}\n"}, {"b.php", "<?php\n" + use}},
             "b.php:run", "a.php:Lib\\help"),
        "none");
}

// `define('FLAG', 1)` declares FLAG only when it calls the builtin: function
// names are case-insensitive, and `use function X as define` makes it X. Only an
// import that binds `define` does: `use function Vendor\helper` binds `helper`.
TEST(UnseenNames, APhpDefineIsTheBuiltinsOnly) {
    const auto flag = [](const std::string& defines) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"a.php", "<?php\n" + defines}});
        return std::ranges::count(g.dump_edges(), "a.php -contains[resolved]-> a.php:FLAG") != 0;
    };
    EXPECT_TRUE(flag("define('FLAG', 1);\n"));
    EXPECT_TRUE(flag("DEFINE('FLAG', 1);\n"));
    EXPECT_TRUE(flag("Define(value: 1, constant_name: 'FLAG');\n"));
    EXPECT_FALSE(flag("use function Vendor\\noop as define;\ndefine('FLAG', 1);\n"));
    EXPECT_FALSE(
        flag("use function Vendor\\noop as DEFINE;\ndefine(value: 1, constant_name: 'FLAG');\n"));
    EXPECT_FALSE(flag("use function Vendor\\{noop as define};\ndefine('FLAG', 1);\n"));
    EXPECT_FALSE(flag("use function Vendor\\define;\ndefine('FLAG', 1);\n"));
    EXPECT_FALSE(flag("use function Vendor\\noop as define, Vendor\\x;\ndefine('FLAG', 1);\n"));
    EXPECT_FALSE(flag("use Vendor\\{Tool, function noop as define};\ndefine('FLAG', 1);\n"));
    EXPECT_FALSE(flag("use function A\\x;\nuse function B\\noop as define;\ndefine('FLAG', 1);\n"));
    EXPECT_FALSE(flag("use function Vendor\\DEFINE;\ndefine('FLAG', 1);\n"));
    EXPECT_FALSE(flag("use function Vendor\\x, Vendor\\noop as define;\ndefine('FLAG', 1);\n"));
    EXPECT_FALSE(flag("use function B\\noop as define;\nuse function A\\x;\ndefine('FLAG', 1);\n"));
    for (const std::string other :
         {"use function Vendor\\helper;\n", "use function Vendor\\define as helper;\n",
          "use function Vendor\\{helper, other};\n", "use Vendor\\{Tool, function helper};\n",
          "use function Vendor\\helper, Vendor\\other;\n"}) {
        EXPECT_TRUE(flag(other + "define('FLAG', 1);\n")) << other;
        EXPECT_TRUE(flag(other + "define(value: 1, constant_name: 'FLAG');\n")) << other;
    }
    // A class's `use` binds no function; one after the call binds none of it.
    EXPECT_TRUE(flag("use Vendor\\Tool;\ndefine('FLAG', 1);\n"));
    EXPECT_TRUE(flag("use Vendor\\{define, function noop};\ndefine('FLAG', 1);\n"));
    EXPECT_TRUE(flag("define('FLAG', 1);\nuse function Vendor\\noop as define;\n"));
}

TEST(UnseenNames, APhpNamePathIsReadWhole) {
    const std::string lib = "<?php\nnamespace Acme\\Shapes;\nfunction area() {}\nclass Circle {}\n";
    const std::string decoy = "<?php\nnamespace Other;\nfunction area() {}\nclass Circle {}\n";
    const auto use = [&](const std::string& source, const std::string& name) {
        const Files files{{"a.php", lib}, {"d.php", decoy}, {"use.php", "<?php\n" + source}};
        EXPECT_EQ(edge(files, "use.php", "d.php:Other::" + name), "none") << source;
        return edge(files, "use.php", "a.php:Acme\\Shapes\\" + name);
    };
    EXPECT_EQ(use("function f() { Acme\\Shapes\\area(); }\n", "area"), "certain");
    EXPECT_EQ(use("namespace App;\nfunction f() { \\Acme\\Shapes\\area(); }\n", "area"), "certain");
    EXPECT_EQ(use("namespace Acme;\nfunction f() { Shapes\\area(); }\n", "area"), "certain");
    EXPECT_EQ(use("function f() { new \\Acme\\Shapes\\Circle(); }\n", "Circle"), "certain");
    EXPECT_EQ(use("function f() { Missing\\area(); }\n", "area"), "none");
}

TEST(UnseenNames, AnAnnotationThroughAModulesNameIsThatModulesType) {
    const Files files{
        {"api.ts", "export interface Store { a: 1 }\n"},
        {"decoy.ts", "export interface Store { a: 1 }\n"},
        {"use.ts", "import * as api from './api';\nexport function f(s: api.Store) {}\n"}};
    EXPECT_EQ(edge(files, "use.ts:f", "api.ts:Store"), "certain");
    EXPECT_EQ(edge(files, "use.ts:f", "decoy.ts:Store"), "none");
}

// Who asks for `Store` finds the annotation: by the name, on what stands before it.
TEST(UnseenNames, AnAnnotationIsAReferenceOfTheTypesOwnName) {
    const auto facts =
        test::extract("typescript", "import * as api from './api';\n"
                                    "export function f(s: api.Store, api: api.low.Shelf) {}\n");
    std::string types;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.context[r] == extract::RefContext::type) {
            types += std::string(facts.str(facts.refs.receiver[r])) + "|" +
                     std::string(facts.str(facts.refs.name[r])) + "\n";
        }
    }
    EXPECT_EQ(types, "api|Store\napi.low|Shelf\n");
}

TEST(UnseenNames, CFindsWhatCppDefinesWithCLinkage) {
    const std::string lib = "extern \"C\" {\nint opened() { return 1; }\n"
                            "static int hidden() { return 1; }\n}\n"
                            "namespace lib { extern \"C\" int spaced() { return 1; } }\n"
                            "int mangled() { return 1; }\n";
    const auto call = [&](const std::string& name, const std::string& target) {
        return edge({{"lib.cpp", lib}, {"use.c", "int use(void) { return " + name + "(); }\n"}},
                    "use.c", "lib.cpp:" + target);
    };
    EXPECT_EQ(call("opened", "opened"), "certain");
    EXPECT_EQ(call("spaced", "lib::spaced"), "certain");
    EXPECT_EQ(call("mangled", "mangled"), "candidate");
    EXPECT_EQ(call("hidden", "hidden"), "none");
}

TEST(UnseenNames, ALuaLocalIsItsFilesOwn) {
    const std::string use = "function run() help() end\n";
    EXPECT_EQ(edge({{"a.lua", "function help() end\n"}, {"b.lua", use}}, "b.lua:run", "a.lua:help"),
              "candidate");
    EXPECT_EQ(
        edge({{"a.lua", "local function help() end\n"}, {"b.lua", use}}, "b.lua", "a.lua:help"),
        "none");
}

// `handler()` calls the argument, whatever else is named handler.
TEST(UnseenNames, APythonParameterShadowsAFunctionInACall) {
    const Files files{{"a.py", "def handler(): pass\n"
                               "def run(handler): handler()\n"
                               "def outer(handler):\n    def inner(): handler()\n"
                               "def plain(): handler()\n"}};
    EXPECT_EQ(edge(files, "a.py:run", "a.py:handler"), "none");
    EXPECT_EQ(edge(files, "a.py:outer.inner", "a.py:handler"), "none");
    EXPECT_EQ(edge(files, "a.py:plain", "a.py:handler"), "certain");
}

TEST(UnseenNames, ARubyConstructionKeepsThePathOfItsType) {
    const std::string body = "  class Circle\n    def area\n    end\n  end\nend\n";
    const Files files{{"a.rb", "module Shapes\n" + body},
                      {"b.rb", "module Maps\n" + body},
                      {"use.rb", "def run\n  c = Shapes::Circle.new\n  c.area\nend\n"}};
    EXPECT_EQ(edge(files, "use.rb:run -calls", "a.rb:Shapes::Circle::area"), "certain");
    EXPECT_EQ(edge(files, "use.rb:run -calls", "b.rb:Maps::Circle::area"), "none");
}

TEST(UnseenNames, AJavaAnonymousClassInstantiatesItsInterface) {
    EXPECT_EQ(edge({{"main/p/I.java", "package p;\ninterface I { void f(); }\n"},
                    {"test/p/B.java", "package p;\nclass B { Object run() {\n"
                                      "return new I() { public void f() {} }; } }\n"}},
                   "test/p/B.java", "main/p/I.java:I"),
              "certain");
}

TEST(PhpNamespaces, ALeadingSeparatorStartsAtTheGlobalNamespace) {
    const std::string acme = "<?php\nnamespace Acme;\nfunction area() {}\nfunction other() {}\n";
    const std::string app = "<?php\nnamespace App\\Acme;\nfunction area() {}\n";
    const auto calls = [&](const std::string& call) {
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"acme.php", acme},
                       {"app.php", app},
                       {"global.php", "<?php\nfunction area() {}\n"},
                       {"use.php", "<?php\nnamespace App;\nfunction area() {}\n"
                                   "function use_it() { " +
                                       call + "; }\n"}});
        std::string out;
        for (const auto& e : g.dump_edges()) {
            if (e.starts_with("use.php:App\\use_it -calls")) {
                out += e.substr(e.find('['));
            }
        }
        return out;
    };
    EXPECT_EQ(calls("\\Acme\\area()"), "[resolved]-> acme.php:Acme\\area");
    EXPECT_EQ(calls("Acme\\area()"), "[resolved]-> app.php:App\\Acme\\area");
    EXPECT_EQ(calls("\\App\\Acme\\area()"), "[resolved]-> app.php:App\\Acme\\area");
    EXPECT_EQ(calls("Acme\\other()"), "") << "App\\Acme has none, and no other is meant";
    EXPECT_EQ(calls("\\area()"), "[resolved]-> global.php:area");
    EXPECT_EQ(calls("area()"), "[resolved]-> use.php:App\\area");
    EXPECT_EQ(calls("\\App\\nothing()"), "");
}

} // namespace
