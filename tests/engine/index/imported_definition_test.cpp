// An import takes a definition, and neither a name nor the file that has one: a file may define
// several of one name, one of them in a function, a class or a namespace, and it may be the file
// that asks. Every way to take a name, beside every place that has another definition of it.
#include "engine/index/reference_sites.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <ostream>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

class ImportedDefinition : public NameUses {
protected:
    /// The one definition of that whole name: `a/mod.ts:f` is no `Box.f`.
    std::uint32_t exact(const std::string& path, const std::string& name) const {
        const auto& t = snap_->symbols();
        std::vector<std::uint32_t> out;
        for (std::uint32_t row = 0; row < t.size(); ++row) {
            if (t.path(row) == path && t.qualified_name(row) == name) {
                out.push_back(snap_->row_node(row));
            }
        }
        EXPECT_EQ(out.size(), 1U) << path << ":" << name;
        return out.empty() ? 0 : out.front();
    }

    /// Every line that takes a symbol by its name, with a `?` where that is not proven. A rename
    /// writes them but for what is another name of it (renamed_names_test.cpp).
    Lines told_as(std::uint32_t symbol) const {
        const indexer::NameScan scan{.root = repo()};
        Lines out;
        for (const auto& s : indexer::settled_sites(*snap_, symbol, scan, true)) {
            out.insert(at(s.file, s.line) + (s.certain ? "" : "?"));
        }
        const auto uses = indexer::unexplained_uses(*snap_, symbol, scan);
        for (const auto& use : uses.taken) {
            out.insert(at(use.file, use.line));
        }
        for (const auto& use : uses.unexplained) {
            out.insert(at(use.file, use.line) + "?");
        }
        return out;
    }

    /// That each of `lines` takes `ours` for certain, and that none is told of `other`.
    void expect_taken(const std::vector<std::string>& lines, std::uint32_t ours,
                      std::uint32_t other) const {
        const auto its = told_as(ours);
        const auto others = told_as(other);
        for (const auto& line : lines) {
            EXPECT_TRUE(its.contains(line)) << line;
            EXPECT_FALSE(its.contains(line + "?")) << line;
            EXPECT_FALSE(others.contains(line)) << line << " of the other one";
            EXPECT_FALSE(others.contains(line + "?")) << line << " of the other one";
        }
    }
};

/// A way to take `f` of the module, and the lines that name it.
struct Way {
    std::string what;
    std::string statement; // line 2 of the file that asks
    Files files;
    std::vector<std::string> lines;

    friend void PrintTo(const Way& c, std::ostream* out) { *out << c.what; }
};

/// Another `f`, beside the one that the module hands out.
struct Beside {
    std::string what;
    std::string text;
    std::string spec;
    std::string use;

    friend void PrintTo(const Beside& c, std::ostream* out) { *out << c.what; }
};

/// `here`: the file that asks has the other one, and not the module.
using Crossed = std::tuple<Way, Beside, bool>;

class Definitions : public ImportedDefinition, public testing::WithParamInterface<Crossed> {
protected:
    /// `asks` begins as every file that asks does, and has the statement in line 2.
    void check(const std::string& module_path, const std::string& module,
               const std::string& asks_path, const std::string& asks) {
        const auto& [way, beside, here] = GetParam();
        Files files{{module_path, module + (here ? "" : beside.text)},
                    {asks_path, asks + (here ? beside.text : beside.use)}};
        files.insert(files.end(), way.files.begin(), way.files.end());
        load(files);
        expect_taken(way.lines, exact(module_path, "f"),
                     exact(here ? asks_path : module_path, beside.spec));
    }
};

class ScriptDefinitions : public Definitions {};

TEST_P(ScriptDefinitions, AreToldApart) {
    const auto& way = std::get<Way>(GetParam());
    check("a/mod.ts", "export function f() {}\nexport default f;\n", "use.ts",
          "import * as m from './a/mod';\n" + way.statement + "\nexport const one = () => f();\n");
}

INSTANTIATE_TEST_SUITE_P(
    EachWay, ScriptDefinitions,
    testing::Combine(
        testing::Values(Way{"from its file", "import { f } from './a/mod';", {}, {"use.ts:2"}},
                        Way{"as the default", "import f from './a/mod';", {}, {"use.ts:2"}},
                        Way{"handed on", "export { f } from './a/mod';", {}, {"use.ts:2"}},
                        Way{"by a star",
                            "import { f } from './hub';",
                            {{"hub.ts", "export * from './a/mod';\n"}},
                            {"use.ts:2"}},
                        Way{"by its name",
                            "import { f } from './hub';",
                            {{"hub.ts", "export { f } from './a/mod';\n"}},
                            {"use.ts:2", "hub.ts:1"}},
                        Way{"imported first",
                            "import { f } from './hub';",
                            {{"hub.ts", "import { f } from './a/mod';\nexport { f };\n"}},
                            {"use.ts:2", "hub.ts:1", "hub.ts:2"}},
                        Way{"by another name and back",
                            "import { f } from './hub';",
                            {{"hub.ts", "export { g as f } from './far';\n"},
                             {"far.ts", "export { f as g } from './a/mod';\n"}},
                            {"use.ts:2", "hub.ts:1", "far.ts:1"}},
                        Way{"required", "const { f } = require('./a/mod');", {}, {"use.ts:2"}}),
        testing::Values(Beside{"in a function",
                               "export function outer() {\n  function f() {}\n  return f();\n}\n",
                               "outer.f", ""},
                        Beside{"in a namespace",
                               "export namespace Box {\n  export function f() {}\n"
                               "  export const low = () => f();\n}\n",
                               "Box.f", "export const two = () => m.Box.f();\n"},
                        Beside{"in a class",
                               "export class Tin {\n  f() {}\n  low() { this.f(); }\n}\n", "Tin.f",
                               "export const two = () => new m.Tin().f();\n"},
                        Beside{"in an object", "export const pot = {\n  f() {},\n};\n", "pot.f",
                               "export const two = () => m.pot.f();\n"}),
        testing::Bool()));

class PythonDefinitions : public Definitions {};

TEST_P(PythonDefinitions, AreToldApart) {
    const auto& way = std::get<Way>(GetParam());
    check("a/mod.py", "def f():\n    pass\n\n\n", "use.py",
          "import a.mod\n" + way.statement + "\n\n\ndef one():\n    f()\n\n\n");
}

INSTANTIATE_TEST_SUITE_P(
    EachWay, PythonDefinitions,
    testing::Combine(
        testing::Values(
            Way{"from its file", "from a.mod import f", {{"a/__init__.py", ""}}, {"use.py:2"}},
            Way{"by a star",
                "from hub import f",
                {{"a/__init__.py", ""}, {"hub.py", "from a.mod import *\n"}},
                {"use.py:2"}},
            Way{"by its name",
                "from hub import f",
                {{"a/__init__.py", ""}, {"hub.py", "from a.mod import f\n"}},
                {"use.py:2", "hub.py:1"}}),
        testing::Values(Beside{"in a function",
                               "def outer():\n    def f():\n        pass\n    return f()\n",
                               "outer.f", ""},
                        Beside{"a method", "class Tin:\n    def f(self):\n        pass\n", "Tin.f",
                               "def two():\n    a.mod.Tin().f()\n"},
                        Beside{"an attribute", "class Tin:\n    f = 3\n    low = f * 2\n", "Tin.f",
                               "def two():\n    return a.mod.Tin.f\n"},
                        Beside{"a class in a class", "class Pot:\n    class f:\n        pass\n",
                               "Pot.f", "def two():\n    return a.mod.Pot.f()\n"}),
        testing::Bool()));

class RustDefinitions : public Definitions {};

TEST_P(RustDefinitions, AreToldApart) {
    const auto& way = std::get<Way>(GetParam());
    check("src/a.rs", "pub fn f() {}\n", "src/user.rs",
          "use crate::a;\n" + way.statement + "\n\npub fn one() {\n    f()\n}\n");
}

const Files kCrate{
    {"Cargo.toml", "[package]\nname = \"k\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
    {"src/lib.rs", "pub mod a;\npub mod hub;\npub mod user;\n"}};

Files in_crate(const std::string& hub) {
    auto out = kCrate;
    out.emplace_back("src/hub.rs", hub);
    return out;
}

INSTANTIATE_TEST_SUITE_P(
    EachWay, RustDefinitions,
    testing::Combine(
        testing::Values(
            Way{"from its file", "use crate::a::f;", in_crate(""), {"src/user.rs:2"}},
            Way{"beside another", "use crate::a::{self as b, f};", in_crate(""), {"src/user.rs:2"}},
            Way{"all of it in braces", "use {crate::a::{f}};", in_crate(""), {"src/user.rs:2"}},
            Way{"by `super`", "use super::a::f;", in_crate(""), {"src/user.rs:2"}},
            Way{"handed on", "pub use crate::a::f;", in_crate(""), {"src/user.rs:2"}},
            Way{"by a glob",
                "use crate::hub::f;",
                in_crate("pub use crate::a::*;\n"),
                {"src/user.rs:2"}},
            Way{"by its name",
                "use crate::hub::f;",
                in_crate("pub use super::a::f;\n"),
                {"src/user.rs:2", "src/hub.rs:1"}}),
        testing::Values(Beside{"in a function", "pub fn outer() {\n    fn f() {}\n    f();\n}\n",
                               "outer::f", ""},
                        Beside{"in a module", "pub mod low {\n    pub fn f() {}\n}\n", "low::f",
                               "pub fn two() {\n    a::low::f()\n}\n"},
                        Beside{"a method",
                               "pub struct Tin;\nimpl Tin {\n    pub fn f(&self) {}\n}\n", "Tin::f",
                               "pub fn two(tin: a::Tin) {\n    tin.f()\n}\n"}),
        testing::Bool()));

// `declare module './store'` is of the file that its own folder calls so: each has another.
TEST_F(ImportedDefinition, WhatIsDeclaredForAFileIsOfItsFolder) {
    load({{"a/store.ts", "export class Store {}\n"},
          {"a/plugin.ts", "import './store';\ndeclare module './store' {\n"
                          "  export interface Extra { more: string }\n}\n"},
          {"a/use.ts",
           "import { Extra } from './store';\nexport const one = (e: Extra) => e.more;\n"},
          {"b/store.ts", "export interface Extra { b: number }\n"},
          {"b/use.ts",
           "import { Extra } from './store';\nexport const two = (e: Extra) => e.b;\n"}});
    const auto declared = told_as(node("a/plugin.ts:Extra"));
    EXPECT_TRUE(declared.contains("a/use.ts:1"));
    EXPECT_FALSE(declared.contains("b/use.ts:1") || declared.contains("b/use.ts:1?"));
    EXPECT_TRUE(told_as(exact("b/store.ts", "Extra")).contains("b/use.ts:1"));
}

// What `require` gives has no name, and a hub that hands it on gives it one: whether a rename has
// to write who imports that, nobody says, and it was not even told.
TEST_F(ImportedDefinition, WhatRequireGivesIsToldWhereItIsHandedOn) {
    load({{"run.ts", "function run(): number { return 1; }\nexport = run;\n"},
          {"hub.ts", "import run = require('./run');\nexport { run };\n"},
          {"use.ts", "import { run } from './hub';\nexport const one = () => run();\n"},
          {"go.js", "function go() { return 1; }\nmodule.exports = go;\n"},
          {"hubgo.js", "const go = require('./go');\nexport { go };\n"},
          {"usego.js", "import { go } from './hubgo';\nexport const one = { go };\n"}});
    const auto told_of = [&](const std::string& path, const std::string& name,
                             const std::string& line) {
        const auto lines = told_as(exact(path, name));
        return lines.contains(line) || lines.contains(line + "?");
    };
    EXPECT_TRUE(told_of("run.ts", "run", "use.ts:1"));
    EXPECT_TRUE(told_of("go.js", "go", "usego.js:1"));
}

// Two types of one name in one file, and a type of the name in the file that asks.
TEST_F(ImportedDefinition, OfALanguageWithPackagesIsOneOfTheWholeName) {
    load({{"shop/Till.kt", "package shop\n\nclass Purse\nclass Till {\n    class Purse\n"
                           "    fun low() = Purse()\n}\n"},
          {"app/Use.kt", "package app\n\nimport shop.Purse\nimport shop.Till\n\n"
                         "fun one() = Purse()\nfun two() = Till.Purse()\n"},
          {"app/Own.kt", "package app\n\nimport shop.Purse\n\nclass Low {\n    class Purse\n"
                         "    fun low() = Purse()\n}\n\nfun three() = Purse()\n"},
          {"app/Till.php", "<?php\nnamespace App;\n\nclass Till {}\n\nnamespace App\\Low;\n\n"
                           "class Till {}\n"},
          {"use.php", "<?php\nuse App\\Till;\n\nfunction one() { return new Till(); }\n"
                      "function two() { return new \\App\\Low\\Till(); }\n"}});
    const auto purse = exact("shop/Till.kt", "Purse");
    const std::vector<std::string> its{"app/Use.kt:3", "app/Use.kt:6", "app/Own.kt:3",
                                       "app/Own.kt:10"};
    expect_taken(its, purse, exact("shop/Till.kt", "Till.Purse"));
    expect_taken(its, purse, exact("app/Own.kt", "Low.Purse"));
    expect_taken({"use.php:2"}, exact("app/Till.php", "App\\Till"),
                 exact("app/Till.php", "App\\Low\\Till"));
}

// A class calls what it has from its base bare, whatever the file imports by that name.
TEST_F(ImportedDefinition, ABareCallOfAnInheritedMethodSaysNothingOfAnImport) {
    load({{"shop/Low.java", "package shop;\n\npublic class Low {\n"
                            "  public int open() { return 1; }\n}\n"},
          {"app/Use.java", "package app;\n\nimport shop.Low;\nimport static gen.Low.open;\n\n"
                           "class Use extends Low {\n  int one() { return open(); }\n}\n"}});
    EXPECT_FALSE(told_as(exact("shop/Low.java", "Low.open")).contains("app/Use.java:4"));
}

// `use super::Coin` is in about every file with tests, and its `super` is the file itself.
TEST_F(ImportedDefinition, OfRustIsFoundInTheFileThatAsks) {
    auto files = kCrate;
    files.insert(
        files.end(),
        {{"src/hub.rs", ""},
         {"src/a.rs", "pub struct Coin(pub u32);\npub fn open() -> Coin { Coin(1) }\n\n"
                      "#[cfg(test)]\nmod tests {\n    use super::{open, Coin};\n\n    #[test]\n"
                      "    fn opens() {\n        let c: Coin = open();\n    }\n}\n\n"
                      "#[cfg(test)]\nmod more {\n    use super::Coin;\n    use super::open;\n}\n"},
         {"src/user.rs", "mod low {\n    pub struct Tin;\n}\nuse low::Tin;\n\n"
                         "pub fn one() -> Tin { Tin }\n\nmod tests {\n    use super::Tin;\n}\n"}});
    load(files);
    const auto coin = told_as(exact("src/a.rs", "Coin"));
    EXPECT_TRUE(coin.contains("src/a.rs:6") && coin.contains("src/a.rs:16"));
    const auto opened = told_as(exact("src/a.rs", "open"));
    EXPECT_TRUE(opened.contains("src/a.rs:6") && opened.contains("src/a.rs:17"));
    const auto tin = told_as(exact("src/user.rs", "low::Tin"));
    EXPECT_TRUE(tin.contains("src/user.rs:4") && tin.contains("src/user.rs:9"));
    for (const auto& lines : {coin, opened, tin}) {
        EXPECT_TRUE(std::ranges::none_of(lines, [](const auto& l) { return l.ends_with('?'); }));
    }
}

// The file takes a name of one module and has its own of that name, or another module's.
TEST_F(ImportedDefinition, OfRustIsNoOtherOfTheName) {
    load({{"Cargo.toml", kCrate.front().second},
          {"src/lib.rs", "pub mod till;\npub mod bank;\npub mod shop;\n"},
          {"src/bank.rs", "pub enum Error { Poor }\npub struct Desk { pub n: u32 }\n"},
          {"src/shop/mod.rs", "pub mod desk;\npub enum Error { Closed }\n"},
          {"src/shop/desk.rs", "use crate::bank::Desk;\nuse super::Error;\n\n"
                               "pub fn shut(d: &Desk) -> Error { Error::Closed }\n"},
          {"src/till.rs", "use crate::bank::Desk;\n\npub enum Error { Shut }\n\n"
                          "pub fn open(d: &Desk) -> Result<u32, Error> { Err(Error::Shut) }\n\n"
                          "#[cfg(test)]\nmod tests {\n    use super::Error;\n\n"
                          "    fn check(e: Error) -> bool { matches!(e, Error::Shut) }\n}\n"}});
    const auto till = exact("src/till.rs", "Error");
    const auto shop = exact("src/shop/mod.rs", "Error");
    expect_taken({"src/till.rs:9"}, till, shop);
    expect_taken({"src/shop/desk.rs:2"}, shop, till);
    expect_taken({"src/till.rs:9"}, till, exact("src/bank.rs", "Error"));
}

TEST_F(ImportedDefinition, OfRustMayBeOneOfTwoInAStatement) {
    auto files = kCrate;
    files.insert(files.end(), {{"src/a.rs", "pub struct Till;\n"},
                               {"src/hub.rs", "pub struct Till;\n"},
                               {"src/user.rs",
                                "use {\n    crate::a::Till,\n    crate::hub::Till as Other,\n};\n\n"
                                "pub fn one(t: Till, o: Other) {}\n"}});
    load(files);
    const auto till = exact("src/a.rs", "Till");
    const auto other = exact("src/hub.rs", "Till");
    expect_taken({"src/user.rs:2", "src/user.rs:6"}, till, other);
    expect_taken({"src/user.rs:3"}, other, till);
}

// `x.f()` of an `x` that nobody knows may be of the module's `f`, and says nothing of the statement
// that takes it: that was as unsure as the least sure use in its file.
TEST_F(ImportedDefinition, IsAsProvenBesideAGuessAsAlone) {
    const std::string python = "from a.mod import f\n\n\ndef two(x):\n    x.f()\n";
    const std::string script =
        "import { f } from './a/mod';\nexport const two = (x: any) => x.f();\n";
    auto files = kCrate;
    files.insert(files.end(),
                 {{"a/__init__.py", ""},
                  {"a/mod.py", "def f():\n    pass\n"},
                  {"guess.py", python},
                  {"both.py", python + "\n\ndef one():\n    f()\n"},
                  {"a/mod.ts", "export function f() {}\n"},
                  {"guess.ts", script},
                  {"both.ts", script + "export const one = () => f();\n"},
                  {"src/a.rs", "pub fn f() {}\n"},
                  {"src/hub.rs", ""},
                  {"src/user.rs", "use crate::a::f;\n\npub fn two() {\n    run!(f);\n}\n"}});
    load(files);
    for (const auto& [module, lines] : {std::pair{"a/mod.py", std::vector{"guess.py", "both.py"}},
                                        {"a/mod.ts", {"guess.ts", "both.ts"}},
                                        {"src/a.rs", {"src/user.rs"}}}) {
        const auto symbol = exact(module, "f");
        const auto told = told_as(symbol);
        const auto sites = indexer::reference_sites(*snap_, symbol);
        for (const std::string file : lines) {
            EXPECT_TRUE(told.contains(file + ":1")) << file;
            EXPECT_TRUE(std::ranges::any_of(sites,
                                            [&](const indexer::ReferenceSite& site) {
                                                return snap_->files()[site.file]->path == file &&
                                                       !site.certain;
                                            }))
                << file << " has no guess: this proves nothing";
        }
    }
}

// What a crate that is not here has is none of ours, and it kept a rename from being written.
TEST_F(ImportedDefinition, OfRustMayBeOfACrateThatIsNotHere) {
    auto files = kCrate;
    files.insert(files.end(),
                 {{"src/a.rs", "pub struct Error;\n"},
                  {"src/hub.rs", "pub use std::fmt::Error;\n"},
                  {"src/user.rs", "use crate::a;\nuse std::fmt::Error;\n\n"
                                  "pub fn one(e: a::Error) -> Error { Error }\n\nmod low {\n"
                                  "    use crate::a;\n    use crate::hub::Error;\n\n"
                                  "    pub fn two(e: a::Error) -> Error { Error }\n}\n"}});
    load(files);
    const auto lines = told_as(exact("src/a.rs", "Error"));
    for (const std::string line : {"src/user.rs:2", "src/user.rs:8", "src/hub.rs:1"}) {
        EXPECT_FALSE(lines.contains(line) || lines.contains(line + "?")) << line;
    }
}

// A path that starts at nothing the file has was taken for one of a crate that is not here, and its
// uses vanished from a rename. It may start at a `use` of the function, at a module that a macro
// writes, or at a crate whose manifest somebody is in the middle of writing.
TEST_F(ImportedDefinition, OfRustIsToldWhereNobodyKnowsTheStart) {
    const std::string package = "[package]\nversion = \"0.1.0\"\nedition = \"2021\"\nname = ";
    load({{"Cargo.toml", "[workspace]\nmembers = [\"app\", \"kit\"]\n"},
          {"kit/Cargo.toml", "[package\nname = \"kit\"\n"},
          {"kit/src/lib.rs", "pub struct Till;\n"},
          {"app/Cargo.toml", package + "\"app\"\n[dependencies]\nkit = { path = \"../kit\" }\n"
                                       "libc = \"0.2\"\ncfg-if = \"1\"\n"},
          {"app/src/lib.rs", "pub mod shop;\npub mod sys;\npub mod user;\n"},
          {"app/src/shop.rs", "pub fn open() {}\npub fn shut() {}\n"},
          {"app/src/sys/mod.rs", "pub use libc::*;\ncfg_if::cfg_if! {\n    if #[cfg(unix)] {\n"
                                 "        mod unix;\n        pub use self::unix::*;\n    }\n}\n"},
          {"app/src/sys/unix.rs", "pub fn undock() {}\n"},
          {"app/src/user.rs", "use crate::sys::undock;\nuse kit::Till;\n\npub fn one() {\n"
                              "    use crate::shop;\n    use shop::{open, shut};\n    undock();\n"
                              "    open();\n}\n"}});
    const auto told = [&](const std::string& path, const std::string& name, int line) {
        const auto lines = told_as(exact(path, name));
        const auto at = "app/src/user.rs:" + std::to_string(line);
        return lines.contains(at) ? "proven" : lines.contains(at + "?") ? "open" : "";
    };
    EXPECT_STREQ(told("app/src/shop.rs", "open", 6), "proven");
    EXPECT_STRNE(told("app/src/shop.rs", "open", 8), "");
    EXPECT_STREQ(told("app/src/sys/unix.rs", "undock", 1), "open");
    EXPECT_STREQ(told("app/src/sys/unix.rs", "undock", 7), "open");
    EXPECT_STREQ(told("kit/src/lib.rs", "Till", 2), "open");
}

// The functions that an `import` of Elixir takes are the keys of a list, and none was told.
TEST_F(ImportedDefinition, OfElixirIsAKeyOfTheImport) {
    load(
        {{"lib/till.ex", "defmodule Shop.Till do\n  def open(n), do: n\n\n  defmodule Low do\n"
                         "    def open(n), do: n\n  end\nend\n"},
         {"lib/other.ex", "defmodule Bank.Till do\n  def open(n), do: n + 1\nend\n"},
         {"lib/only.ex", "defmodule Only do\n  import Shop.Till, only: [open: 1]\n"
                         "  def one, do: open(1)\nend\n"},
         {"lib/all_but.ex", "defmodule AllBut do\n  alias Shop.Till\n"
                            "  import Till, except: [open: 1]\n  def two, do: Till.open(1)\nend\n"},
         {"lib/low.ex", "defmodule Lower do\n  import Shop.Till.Low, only: [open: 1]\nend\n"},
         {"lib/options.ex", "defmodule Options do\n  use Shop.Till, open: 1\nend\n"}});
    const auto till = exact("lib/till.ex", "Shop.Till.open");
    const auto low = exact("lib/till.ex", "Shop.Till.Low.open");
    expect_taken({"lib/only.ex:2", "lib/all_but.ex:3"}, till, low);
    expect_taken({"lib/only.ex:2", "lib/all_but.ex:3"}, till,
                 exact("lib/other.ex", "Bank.Till.open"));
    expect_taken({"lib/low.ex:2"}, low, till);
    EXPECT_FALSE(told_as(till).contains("lib/options.ex:2"));
}

} // namespace
} // namespace ulsp::test
