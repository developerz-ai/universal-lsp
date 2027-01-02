// What a spec has to start with to be a library's (engine/src/index/workspace_words.hpp).
#include "index/name_subject.hpp"
#include "index/workspace_words.hpp"
#include "name_uses_fixture.hpp"

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

class WorkspaceWords : public NameUses {};

// After a line break and a tab an alias was no word of the workspace. What came through it was a
// library's then, and a rename of the function said nothing of its uses there.
TEST_F(WorkspaceWords, AnAliasIsReadWhateverStandsBeforeIt) {
    const std::vector<std::string> gaps{"", " ", "\n      ", "\n\t\t\t", "\r\n\t"};
    const auto spec = [](const std::string& alias, std::size_t i) {
        return "@" + alias + std::to_string(i);
    };
    Files files{{"lib/price.ts", "export function price(n: number) {\n  return n;\n}\n"}};
    for (std::size_t i = 0; i < gaps.size(); ++i) {
        const auto app = "app" + std::to_string(i);
        std::string paths;
        for (const std::string alias : {"kit", "box"}) {
            paths += (paths.empty() ? "" : ",") + gaps[i] + "\"" + spec(alias, i) +
                     "/*\": [\"../lib/*\"]";
            files.emplace_back(app + "/" + alias + ".ts",
                               "import { price } from '" + spec(alias, i) +
                                   "/price';\n"
                                   "export const all = { run: price };\n");
        }
        files.emplace_back(app + "/tsconfig.json",
                           "{\"compilerOptions\": {\"paths\": {" + paths + "}}}\n");
    }
    load(files);
    const auto uses = told("lib/price.ts:price");
    indexer::WorkspaceWords words(*snap_, repo(), "typescript");
    for (std::size_t i = 0; i < gaps.size(); ++i) {
        for (const std::string alias : {"kit", "box"}) {
            SCOPED_TRACE(spec(alias, i));
            EXPECT_FALSE(words.outside(spec(alias, i) + "/price", "typescript"));
            EXPECT_TRUE(uses.contains("app" + std::to_string(i) + "/" + alias + ".ts:2"));
        }
    }
    EXPECT_TRUE(words.outside("@acme/price", "typescript")) << "a library's";
}

// Kotlin leaves the folders that all of a project has in common out, and a file is not called what
// it declares. Such an import was a library's: a rename left it and the calls behind it as they
// were, and told of neither.
TEST_F(WorkspaceWords, APackageHasWhatItsFilesDeclare) {
    const auto use = [](const std::string& package) {
        return "package app\n\nimport " + package + ".open\n\nfun two(): Int = open()\n";
    };
    load({{"shop/Cart.kt", "package shop\n\nfun open(): Int = 1\n"},
          {"src/bank/Desk.kt", "package com.acme.bank\n\nfun open(): Int = 1\n"},
          {"app/One.kt", use("shop")},
          {"app/Two.kt", use("com.acme.bank")}});
    using Lines = std::set<std::string>;
    EXPECT_EQ(listed("shop/Cart.kt:open"), (Lines{"app/One.kt:3", "app/One.kt:5"}));
    EXPECT_EQ(listed("src/bank/Desk.kt:open"), (Lines{"app/Two.kt:3", "app/Two.kt:5"}));
    indexer::WorkspaceWords words(*snap_, repo(), "kotlin");
    EXPECT_FALSE(words.outside("com.acme.bank.open", "kotlin"));
    EXPECT_TRUE(words.outside("com.acme.bank.shut", "kotlin"));
    EXPECT_TRUE(words.outside("com.other.open", "kotlin"));
}

/// A type with a member, a use of it at `used`, one at `own` behind `name`, which the language has,
/// and a file or a folder that is called so but for its case.
struct Builtin {
    std::string handle;
    Files files;
    std::string name;
    std::string language;
    std::string used;
    std::string own;
};

std::vector<Builtin> builtins() {
    return {
        {"src/lib.rs:Till::new",
         {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
          {"src/lib.rs", "mod r#box;\nmod vec;\npub struct Till(u8);\nimpl Till {\n"
                         "    pub fn new() -> Self {\n        Self(1)\n    }\n}\n"},
          {"src/box.rs", "use crate::Till;\npub fn run() {\n    drop(Till::new());\n}\n"},
          {"src/vec.rs", "pub fn run() -> Vec<u8> {\n    Vec::new()\n}\n"}},
         "Vec",
         "rust",
         "src/box.rs:3",
         "src/vec.rs:2"},
        {"till.ts:Till.resolve",
         {{"till.ts",
           "export class Till {\n  static resolve(a: number) {\n    return a;\n  }\n}\n"},
          {"use.ts", "import { Till } from './till';\nexport const a = Till.resolve(1);\n"
                     "export const b = Promise.resolve(2);\n"},
          {"promise.ts", "export const x = 1;\n"}},
         "Promise",
         "typescript",
         "use.ts:2",
         "use.ts:3"},
        {"shop/Till.java:shop.Till.of",
         {{"shop/Till.java", "package shop;\npublic class Till {\n"
                             "    static int of(int a) { return a; }\n}\n"},
          {"shop/Use.java", "package shop;\nclass Use {\n    int a() { return Till.of(1); }\n"
                            "    int b() { return Integer.of(2); }\n}\n"},
          {"shop/integer/Desk.java", "package shop.integer;\npublic class Desk {\n}\n"}},
         "Integer",
         "java",
         "shop/Use.java:3",
         "shop/Use.java:4"},
        {"Till.cs:Shop.Till.Parse",
         {{"Till.cs", "namespace Shop;\npublic class Till {\n"
                      "    public static int Parse(string a) => 1;\n}\n"},
          {"Use.cs",
           "using System;\nnamespace Shop;\nclass Use {\n"
           "    int A() => Till.Parse(\"a\");\n    object B() => Guid.Parse(\"b\");\n}\n"},
          {"GUID.cs", "namespace Shop;\nclass Desk {\n}\n"}},
         "Guid",
         "csharp",
         "Use.cs:4",
         "Use.cs:5"},
        {"Till.swift:Till.random",
         {{"Till.swift", "struct Till {\n    static func random(a: Int) -> Int { return a }\n}\n"},
          {"Use.swift", "func use() {\n    _ = Till.random(a: 1)\n    _ = Int.random(a: 2)\n}\n"},
          {"int.swift", "func other() {\n}\n"}},
         "Int",
         "swift",
         "Use.swift:2",
         "Use.swift:3"},
        {"till.hpp:Till::make",
         {{"till.hpp",
           "#pragma once\nstruct Till {\n    static int make(int a) { return a; }\n};\n"},
          {"use.cpp", "#include \"till.hpp\"\nint use() {\n    String::make(1);\n"
                      "    return Till::make(2);\n}\n"},
          {"string.hpp", "#pragma once\nint other();\n"}},
         "String",
         "cpp",
         "use.cpp:4",
         "use.cpp:3"},
        {"till.dart:Till.parse",
         {{"till.dart", "class Till {\n  static int parse(int a) => a;\n}\n"},
          {"use.dart", "import 'till.dart';\nint use() {\n  Uri.parse('a');\n"
                       "  return Till.parse(2);\n}\n"},
          {"uri.dart", "int other() => 1;\n"}},
         "Uri",
         "dart",
         "use.dart:4",
         "use.dart:3"},
    };
}

// The case of a name is part of it in code, where the file vec.rs made `Vec` a word of the
// workspace: with it there, each `Vec::new()` of a project was asked about by a rename of any
// `new`.
TEST_F(WorkspaceWords, WhatTheLanguageHasIsNoFileThatIsCalledAlmostSo) {
    for (const auto& [handle, files, name, language, used, own] : builtins()) {
        SCOPED_TRACE(handle);
        load(files);
        const auto uses = told(handle);
        EXPECT_TRUE(uses.contains(used));
        EXPECT_FALSE(uses.contains(own));
        indexer::WorkspaceWords words(*snap_, repo(), language);
        EXPECT_TRUE(words.outside_name(name, language));
        EXPECT_FALSE(words.outside(name, language)) << "an import may be written in any case";
        EXPECT_FALSE(words.outside_name("Till", language)) << "declared here";
    }
}

// `enum Value { Vec(..) }` is a `Value::Vec` and never a `Vec` before `::`: with one in any file
// each `Vec::new()` might have been of the workspace, and so each `Promise.resolve()` was.
TEST_F(WorkspaceWords, WhatTheLanguageHasIsNoMemberOfAnEnum) {
    const std::map<std::string, std::pair<std::string, std::string>> enums{
        {"rust", {"src/kind.rs", "pub enum Kind {\n    Vec(u8),\n}\n"}},
        {"typescript", {"kind.ts", "export enum Kind {\n  Promise,\n}\n"}},
        {"swift", {"Kind.swift", "enum Kind {\n    case Int\n}\n"}},
        {"cpp", {"kind.hpp", "enum class Kind {\n    String,\n};\n"}},
        {"dart", {"kind.dart", "enum Kind { Uri }\n"}},
    };
    std::size_t asked = 0;
    for (auto [handle, files, name, language, used, own] : builtins()) {
        const auto kind = enums.find(language);
        if (kind == enums.end()) {
            continue;
        }
        SCOPED_TRACE(handle);
        files.push_back(kind->second);
        load(files);
        ASSERT_FALSE(indexer::resolve_symbol(*snap_, kind->second.first + ":Kind").empty());
        const auto uses = told(handle);
        EXPECT_TRUE(uses.contains(used));
        EXPECT_FALSE(uses.contains(own));
        ++asked;
    }
    EXPECT_EQ(asked, enums.size());
}

// A type, a module and an alias of another file may stand there, and so may a value before a dot.
TEST_F(WorkspaceWords, WhatAnotherFileDeclaresMayStandBeforeAMember) {
    load(
        {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
         {"src/lib.rs", "pub mod kind;\npub mod one;\npub struct Till(u8);\nimpl Till {\n"
                        "    pub fn new() -> Self {\n        Self(1)\n    }\n"
                        "    pub fn open(&self) {}\n}\n"},
         {"src/kind.rs", "pub type Desk = crate::Till;\npub static MAIN: crate::Till = todo!();\n"},
         {"src/one.rs", "use crate::kind::*;\npub fn run() {\n    Desk::new();\n"
                        "    MAIN.open();\n}\n"}});
    EXPECT_TRUE(told("src/lib.rs:Till::new").contains("src/one.rs:3"));
    EXPECT_TRUE(told("src/lib.rs:Till::open").contains("src/one.rs:4"));
}

// What a type is built on is known by its name, and `Till` is a struct here and a trait there. So
// `State::new` was asked about by a rename of `Till::new`, and with allow_heuristic it was taken
// in, with all that it took in itself.
TEST_F(WorkspaceWords, AStructOfRustIsBuiltOnNoOther) {
    load({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
          {"src/lib.rs",
           "pub mod state;\npub mod user;\npub trait Made {\n    fn made() -> Self;\n}\n"
           "pub struct Till(u8);\nimpl Till {\n    pub fn new() -> Self {\n"
           "        Self(1)\n    }\n}\nimpl Made for Till {\n"
           "    fn made() -> Self {\n        Self(2)\n    }\n}\n"},
          {"src/state.rs", "pub trait Till {}\npub struct State;\nimpl Till for State {}\n"
                           "impl State {\n    pub fn new() -> Self {\n        State\n    }\n}\n"},
          {"src/user.rs", "use crate::Made;\npub fn run<T: Made>() -> T {\n    T::made()\n}\n"}});
    EXPECT_FALSE(told("src/lib.rs:Till::new").contains("src/state.rs:5"));
    EXPECT_TRUE(told("src/lib.rs:Till::made").contains("src/user.rs:3")) << "by its trait";
}

// A walk through what a type is built on ends after 256, and takes what it did not reach for
// related. It counted the types it began with: of 300 that are called `State` each was related to
// every other type there is.
TEST_F(WorkspaceWords, ManyTypesOfOneNameAreNotBuiltOnWhateverThereIs) {
    Files files{{"till.ts", "export class Till {\n  open(): void {}\n}\n"},
                {"below.ts", "import { Till } from './till';\n"
                             "export class Below extends Till {\n  open(): void {}\n}\n"}};
    for (int i = 0; i < 300; ++i) {
        files.emplace_back("s" + std::to_string(i) + ".ts",
                           "export class State {\n  open(): void {}\n}\n");
    }
    load(files);
    EXPECT_FALSE(indexer::related_types(*snap_, "State", "Till", "typescript"));
    EXPECT_TRUE(indexer::related_types(*snap_, "Below", "Till", "typescript"));
    EXPECT_TRUE(indexer::related_types(*snap_, "Till", "Below", "typescript"));
    for (const auto& place : told("till.ts:Till.open")) {
        EXPECT_FALSE(place.starts_with('s')) << place;
    }
}

// What a macro writes of its own crate, in any: no tree says more of it than its words.
TEST_F(WorkspaceWords, TheCrateOfAMacroIsOfTheWorkspace) {
    load({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
          {"src/lib.rs", "pub mod kind;\n#[macro_export]\nmacro_rules! kind {\n"
                         "    [open] => { $crate::kind::Kind::Open };\n"
                         "    [shut] => { $crate::Kind::Shut };\n}\npub use kind::Kind;\n"},
          {"src/kind.rs", "pub enum Kind {\n    Open,\n    Shut,\n}\n"}});
    const auto uses = told("src/kind.rs:Kind");
    EXPECT_TRUE(uses.contains("src/lib.rs:4"));
    EXPECT_TRUE(uses.contains("src/lib.rs:5"));
}

// A key of a dictionary is a value, and what stands below it in Python is another statement. What a
// comment above the name ends in is no `.` before it.
TEST_F(WorkspaceWords, AModuleIsHandedOnWhereItIsAValue) {
    const std::vector<std::pair<std::string, bool>> python{
        {"all = [till]\n", true},
        {"all = {till: 1}\n", true},
        {"all = {1: (2, 3), till: 1}\n", true},
        {"api = till\n[1]\n", true},
        {"api = till\n.5\n", true},
        {"all = [\n    # The till.\n    till,\n]\n", true},
        {"all = [\n    1,  # The first.\n    till]\n", true},
        {"one = till.open()\n", false},
        {"one = till[1]\n", false},
        {"one = kit.till\n", false},
        {"if till:\n    pass\n", false},
        {"def go(till: int):\n    pass\n", false},
        {"def go(a: dict, till: int):\n    pass\n", false},
    };
    const std::vector<std::pair<std::string, bool>> script{
        {"const all = [\n  // The till.\n  till,\n];\n", true},
        {"const all = { till: 1 };\n", false},
        {"const all = kit.\n  till;\n", false},
        {"till\n  .open();\n", false},
    };
    Files files;
    const auto add = [&](const auto& cases, const std::string& kind, const std::string& own,
                         const std::string& import) {
        for (std::size_t i = 0; i < cases.size(); ++i) {
            const auto at = std::to_string(i) + "/";
            files.emplace_back(at + "till" + kind, own);
            files.emplace_back(at + "use" + kind, import + cases[i].first);
        }
    };
    add(python, ".py", "def open():\n    return 1\n", "from . import till\n");
    add(script, ".ts", "export function open() { return 1; }\n",
        "import * as till from './till';\n");
    load(files);
    const auto told = [&](const auto& cases, const std::string& kind, const std::string& language) {
        indexer::WorkspaceWords words(*snap_, repo(), language);
        for (std::size_t i = 0; i < cases.size(); ++i) {
            const auto file = snap_->file_index(std::to_string(i) + "/till" + kind);
            ASSERT_TRUE(file.has_value());
            EXPECT_EQ(words.hands_on(*file), cases[i].second) << kind << ": " << cases[i].first;
        }
    };
    told(python, ".py", "python");
    told(script, ".ts", "typescript");
}

// A framework hands files out under names that no code declares: `till` of till.ts, `tillBox` of
// till-box.ts, and `Desk` of the component desk.vue. Ruby makes a module of a folder.
TEST_F(WorkspaceWords, AFileThatANameMayStandForIsOfTheWorkspace) {
    load({{"utils/till.ts", "export default { open() {} };\n"},
          {"utils/till-box.ts", "export default { open() {} };\n"},
          {"components/desk.vue", "<template><p/></template>\n"},
          {"app/components/store/till-row/index.vue", "<template><p/></template>\n"},
          {"app/components/store/Sum.vue", "<template><p/></template>\n"},
          {"Cargo.toml", "[package]\nname = \"shop-kit\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub mod Mutex;\n"},
          {"src/Mutex.rs", "pub fn lock() {}\n"},
          {"lib/json/box.rb", "X = 1\n"}});
    indexer::WorkspaceWords scripts(*snap_, repo(), "typescript");
    for (const auto* name :
         {"till", "tillBox", "TillBox", "Desk", "TillRow", "StoreTillRow", "StoreSum"}) {
        EXPECT_FALSE(scripts.outside_name(name, "typescript")) << name;
    }
    for (const auto* name : {"Till", "TILL", "Promise", "ComponentsDesk", "AppStoreSum"}) {
        EXPECT_TRUE(scripts.outside_name(name, "typescript")) << name;
    }
    indexer::WorkspaceWords rust(*snap_, repo(), "rust");
    for (const auto* name :
         {"Mutex", "r#Mutex", "shop_kit", "crate", "self", "super", "", "$crate", "$given"}) {
        EXPECT_FALSE(rust.outside_name(name, "rust")) << name;
    }
    for (const auto* name : {"mutex", "ShopKit", "std", "Vec"}) {
        EXPECT_TRUE(rust.outside_name(name, "rust")) << name;
    }
    indexer::WorkspaceWords ruby(*snap_, repo(), "ruby");
    EXPECT_FALSE(ruby.outside_name("JSON", "ruby"));
}

/// What stands behind `name` in each file of `files`, held against a method or a function.
struct FileCalledSo {
    std::string handle;
    Files files;
    std::set<std::string> asked;
};

// A constant of Ruby is what some file declares, and a module of Python is there for who imports
// it: neither is a file by its name alone. `JSON.parse` was asked about wherever a json.rb stood.
TEST_F(WorkspaceWords, AFileGivesNoNameThatNobodyBringsIn) {
    const std::string till = "class Till\n  def self.parse(x)\n    x\n  end\nend\n";
    const std::string kind = "class Till:\n    @classmethod\n    def fromkeys(cls, x):\n"
                             "        return x\n";
    const std::string use = "def go(x)\n  JSON.parse(x)\nend\n";
    const std::vector<FileCalledSo> cases{
        {"lib/till.rb:Till.parse",
         {{"lib/till.rb", till},
          {"lib/json.rb", "module Shop\n  def self.dump(x)\n    x\n  end\nend\n"},
          {"lib/use.rb", use}},
         {}},
        {"lib/till.rb:Till.parse",
         {{"lib/till.rb", till}, {"lib/json.rb", "JSON = Till\n"}, {"lib/use.rb", use}},
         {"lib/use.rb:2"}},
        {"lib/till.rb:Till.parse", // not read: it may declare whatever there is
         {{"lib/till.rb", till},
          {"lib/json.rb", "x = '" + std::string(70000, 'x') + "'\n"},
          {"lib/use.rb", use}},
         {"lib/use.rb:2"}},
        {"till.py:Till.fromkeys",
         {{"till.py", kind},
          {"dict.py", "def dump():\n    return 1\n"},
          {"use.py", "dict.fromkeys(2)\n"}},
         {}},
        {"desk/dict.py:fromkeys",
         {{"desk/__init__.py", "__all__ = [name for name in ('dict',)]\n"},
          {"desk/dict.py", "def fromkeys(x):\n    return x\n"},
          {"own.py", "dict.fromkeys(2)\n"},
          {"use.py", "from desk import *\n\ndict.fromkeys(2)\n"}},
         {"use.py:3"}},
    };
    for (const auto& each : cases) {
        load(each.files);
        auto places = told(each.handle);
        places.merge(listed(each.handle));
        EXPECT_EQ(places, each.asked)
            << each.files[1].first << ": " << each.files[1].second.substr(0, 40);
    }
}

} // namespace
} // namespace ulsp::test
