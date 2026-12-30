// A file that uses a symbol may import another of its name: `a.f()` beside `import { f } from
// './hub'`. A rename writes that statement where what it takes is proven to be the symbol, and it
// is not for want of anybody who knows of another: what a hub hands on may be generated and in no
// index. What a module on the way calls otherwise is proven too, and no rename writes it
// (renamed_names_test.cpp).
#include "engine/index/reference_sites.hpp"
#include "name_uses_fixture.hpp"

#include <ostream>
#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

class ImportSites : public NameUses {
protected:
    /// Where `spec` is used by its name, with a `?` where that is not proven.
    Lines sites(const std::string& spec) const {
        Lines out;
        for (const auto& s : indexer::settled_sites(*snap_, node(spec), {.root = repo()})) {
            out.insert(at(s.file, s.line) + (s.certain ? "" : "?"));
        }
        return out;
    }
};

/// Line 2 of a script, which uses `f` of a/mod.ts in line 3.
struct Import {
    std::string what;
    std::string statement;
    Files files;          // beside a/mod.ts and use.ts, or in place of the first
    std::string expected; // "proven", "open", or "another": not told

    friend void PrintTo(const Import& c, std::ostream* out) { *out << c.what; }
};

class ScriptImport : public ImportSites, public testing::WithParamInterface<Import> {};

TEST_P(ScriptImport, IsCertainWhereWhatItTakesIsProven) {
    const auto& c = GetParam();
    Files files{{"a/mod.ts", "export function f() {}\n"}};
    files.insert(files.end(), c.files.begin(), c.files.end());
    files.emplace_back("use.ts", "import * as a from './a/mod';\n" + c.statement +
                                     "\nexport const one = () => a.f();\n");
    load(files);
    Lines expected{"use.ts:3"};
    if (c.expected != "another") {
        expected.insert(c.expected == "proven" ? "use.ts:2" : "use.ts:2?");
    }
    auto found = sites("a/mod.ts:f");
    std::erase_if(found, [](const std::string& line) { return !line.starts_with("use.ts"); });
    EXPECT_EQ(found, expected);
}

const std::string kF = "import { f } from './hub';";
const std::string kMain = "export default function main() {}\n";

INSTANTIATE_TEST_SUITE_P(
    OfAFileThatIsNotThere, ScriptImport,
    testing::Values(
        Import{"itself", "import { f } from './gen';", {}, "open"},
        Import{"by its name", kF, {{"hub.ts", "export { f } from './gen';\n"}}, "open"},
        Import{"by a star", kF, {{"hub.ts", "export * from './gen';\n"}}, "open"},
        Import{"as a whole", kF, {{"hub.ts", "export * as f from './gen';\n"}}, "open"},
        Import{
            "by its default", kF, {{"hub.ts", "export { default as f } from './gen';\n"}}, "open"},
        Import{"imported first",
               kF,
               {{"hub.ts", "import { f } from './gen';\nexport { f };\n"}},
               "open"},
        Import{"two hubs further",
               kF,
               {{"hub.ts", "export * from './far';\n"}, {"far.ts", "export { f } from './gen';\n"}},
               "open"},
        Import{"handed on here",
               "export { f } from './hub';",
               {{"hub.ts", "export { f } from './gen';\n"}},
               "open"},
        Import{
            "a package that is not built",
            "import { f } from '@org/core';",
            {{"core/package.json", R"({"name": "@org/core", "exports": {".": "./dist/index.js"}})"},
             {"core/src/other.ts", "export const x = 1;\n"}},
            "open"},
        Import{
            "what a package has beside its source",
            "import { f } from '@org/core';",
            {{"core/package.json", R"({"name": "@org/core", "exports": {".": "./dist/index.js"}})"},
             {"core/src/index.ts", "export * from './gen';\n"}},
            "open"},
        Import{"a module that is only declared",
               "import { f } from 'bunny';",
               {{"types.d.ts", "declare module 'bunny' {\n  export const other: number;\n}\n"}},
               "open"},
        Import{"by nobody's word", kF, {{"hub.ts", "export const other = 1;\n"}}, "open"},
        Import{"a default without a name",
               "import f from './b';",
               {{"b.ts", "export default () => 1;\n"}},
               "open"}));

INSTANTIATE_TEST_SUITE_P(
    OfAnother, ScriptImport,
    testing::Values(Import{"a default", "import f from './b';", {{"b.ts", kMain}}, "another"},
                    Import{"the default of its own file",
                           "import f from './a/mod';",
                           {{"a/mod.ts", "export function f() {}\n" + kMain}},
                           "another"},
                    Import{"by another name of its own file",
                           "import { g as f } from './a/mod';",
                           {{"a/mod.ts", "export function f() {}\nexport function g() {}\n"}},
                           "another"},
                    Import{"a default handed on by the name",
                           kF,
                           {{"hub.ts", "export { default as f } from './b';\n"}, {"b.ts", kMain}},
                           "another"},
                    Import{"another handed on by the name",
                           kF,
                           {{"hub.ts", "export { main as f } from './b';\n"},
                            {"b.ts", "export function main() {}\n"}},
                           "another"},
                    Import{"a module handed on by the name",
                           kF,
                           {{"hub.ts", "export * as f from './b';\n"}, {"b.ts", kMain}},
                           "another"}));

INSTANTIATE_TEST_SUITE_P(
    OfItself, ScriptImport,
    testing::Values(Import{"from its file", "import { f } from './a/mod';", {}, "proven"},
                    Import{"by a star", kF, {{"hub.ts", "export * from './a/mod';\n"}}, "proven"},
                    Import{
                        "by a star beside a default of the name",
                        kF,
                        {{"hub.ts", "export * from './a/mod';\nexport default function f() {}\n"}},
                        "proven"},
                    Import{"by one of two stars",
                           kF,
                           {{"hub.ts", "export * from './gen';\nexport * from './a/mod';\n"}},
                           "proven"},
                    Import{"by a star beside one of a module that keeps its own",
                           kF,
                           {{"hub.ts", "export * from './a/mod';\nexport * from './b';\n"},
                            {"b.ts", "function f() {}\nf();\nexport {};\n"}},
                           "proven"},
                    Import{"by a star of stars beside one that keeps its own",
                           kF,
                           {{"hub.ts", "export * from './b';\nexport * from './far';\n"},
                            {"far.ts", "export * from './a/mod';\n"},
                            {"b.ts", "function f() {}\nexport const run = f;\n"}},
                           "proven"},
                    Import{"by its name before a star",
                           kF,
                           {{"hub.ts", "export { f } from './a/mod';\nexport * from './gen';\n"}},
                           "proven"},
                    Import{"imported first",
                           kF,
                           {{"hub.ts", "import { f } from './a/mod';\nexport { f };\n"}},
                           "proven"},
                    Import{"as the default",
                           "import f from './a/mod';",
                           {{"a/mod.ts", "export function f() {}\nexport default f;\n"}},
                           "proven"},
                    Import{"as a default that is named",
                           kF,
                           {{"a/mod.ts", "export function f() {}\nexport default f;\n"},
                            {"hub.ts", "export { default as f } from './a/mod';\n"}},
                           "proven"},
                    Import{"by another name and back",
                           kF,
                           {{"hub.ts", "export { g as f } from './far';\n"},
                            {"far.ts", "export { f as g } from './a/mod';\n"}},
                           "proven"},
                    Import{"five hubs further",
                           kF,
                           {{"hub.ts", "export * from './h2';\n"},
                            {"h2.ts", "export * from './h3';\n"},
                            {"h3.ts", "export * from './h4';\n"},
                            {"h4.ts", "export * from './h5';\n"},
                            {"h5.ts", "export * from './h2';\nexport * from './a/mod';\n"}},
                           "proven"},
                    Import{"from the source of a package that is not built",
                           "import { f } from '@org/core';",
                           {{"core/package.json",
                             R"({"name": "@org/core", "exports": {".": "./dist/index.js"}})"},
                            {"core/src/index.ts", "export * from '../../a/mod';\n"}},
                           "proven"}));

// `const f = require('./f')` says nothing of what that is; the call of `f` does, and it is this
// import alone that binds the name.
TEST_F(ImportSites, WhatTheBareNameIsProvenToMeanItsImportTakes) {
    load({{"f.js", "function f() {}\nmodule.exports = f;\n"},
          {"use.js", "const f = require('./f');\nexport const one = () => f();\n"},
          {"b.ts", "export function main() {}\n"},
          {"a/mod.ts", "export function g() {}\n"},
          {"both.ts", "import * as a from './a/mod';\nimport { main as g } from './b';\n"
                      "export const one = () => a.g() ||\n  g();\n"}});
    EXPECT_EQ(sites("f.js:f"), (Lines{"f.js:2", "use.js:1", "use.js:2"}));
    EXPECT_EQ(sites("a/mod.ts:g"), Lines{"both.ts:3"}) << "written two ways, and one is main";
}

TEST_F(ImportSites, WhatIsDeclaredForAModuleIsTakenFromIt) {
    load({{"types.d.ts", "declare module 'virtual:kinds' {\n  export function kind(): void;\n}\n"},
          {"use.ts", "import { kind } from 'virtual:kinds';\nexport const one = () => kind();\n"}});
    EXPECT_EQ(sites("types.d.ts:kind"), (Lines{"use.ts:1", "use.ts:2"}));
}

TEST_F(ImportSites, OfPythonNeedTheSameProof) {
    const std::string use = "\n\n\ndef one():\n    a.mod.f()\n";
    load({{"a/__init__.py", ""},
          {"a/mod.py", "def f():\n    pass\n\n\ndef g():\n    pass\n"},
          {"named/__init__.py", "from .gen import f\n"},
          {"star/__init__.py", "from .gen import *\n"},
          {"hub/__init__.py", "from a.mod import f\n"},
          {"by_name.py", "import a.mod\nfrom named import f" + use},
          {"by_star.py", "import a.mod\nfrom star import f" + use},
          {"by_hub.py", "import a.mod\nfrom hub import f" + use},
          {"by_other.py", "import a.mod\nfrom a.mod import g as f" + use},
          {"by_itself.py", "import a.mod\nfrom a.mod import f" + use}});
    const auto found = sites("a/mod.py:f");
    for (const std::string open : {"by_name.py", "by_star.py", "by_other.py"}) {
        EXPECT_TRUE(found.contains(open + ":2?")) << open;
    }
    for (const std::string proven : {"by_hub.py", "by_itself.py"}) {
        EXPECT_TRUE(found.contains(proven + ":2")) << proven;
    }
}

// A path of Rust that says another folder, and a whole name of PHP that is another one, were taken
// for the file that something else in the code led to.
TEST_F(ImportSites, OfALanguageWithPathsNeedTheSameProof) {
    load({{"Cargo.toml", "[package]\nname = \"k\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "mod a;\nmod gen;\nmod by_path;\nmod by_use;\nmod by_name;\n"},
          {"src/a/mod.rs", "pub mod shop;\n"},
          {"src/a/shop.rs", "pub fn f() {}\n"},
          {"src/gen/mod.rs", "include!(concat!(env!(\"OUT_DIR\"), \"/gen.rs\"));\n"},
          {"src/by_path.rs",
           "use crate::gen::shop::f;\n\npub fn one() {\n    crate::a::shop::f()\n}\n"},
          {"src/by_use.rs", "use crate::a::shop;\nuse crate::gen::shop::f;\n\npub fn one() {\n"
                            "    shop::f()\n}\n"},
          {"src/by_name.rs", "use crate::a::shop;\npub use crate::a::shop::f;\n\npub fn one() {\n"
                             "    shop::f()\n}\n"},
          {"app/Till.php", "<?php\nnamespace App;\n\nclass Till {}\n"},
          {"app/Gen/Other.php", "<?php\nnamespace App\\Gen;\n\nclass Other {}\n"},
          {"other.php",
           "<?php\nuse App\\Gen\\Till;\n\nfunction one() { return new \\App\\Till(); }\n"},
          {"whole.php", "<?php\nuse App\\Till;\n\nfunction two() { return new \\App\\Till(); }\n"},
          {"used.php", "<?php\nuse App\\Till;\n\nfunction three() { return new Till(); }\n"}});
    EXPECT_EQ(sites("src/a/shop.rs:f"),
              (Lines{"src/by_name.rs:2", "src/by_name.rs:5", "src/by_path.rs:1?",
                     "src/by_path.rs:4", "src/by_use.rs:2?", "src/by_use.rs:5"}));
    EXPECT_EQ(sites("app/Till.php:App\\Till"), (Lines{"other.php:2?", "other.php:4", "used.php:2",
                                                      "used.php:4", "whole.php:2", "whole.php:4"}));
}

// `import com.gen.Till` beside `com.shop.Till.open()` was written, and so was the import of a name
// that two functions of the package have.
TEST_F(ImportSites, OfALanguageWithPackagesAreProvenByTheWholeName) {
    load({{"com/shop/Cart.kt", "package com.shop\n\nclass Cart\nclass Purse\n"
                               "fun Cart.total(): Int = 1\nfun Cart.sum(): Int = 2\n"
                               "fun Purse.sum(): Int = 3\n"},
          {"com/app/Use.kt", "package com.app\n\nimport com.shop.Cart\nimport com.shop.Purse\n"
                             "import com.shop.total\nimport com.shop.sum\n\n"
                             "fun one(c: Cart): Int = c.total()\nfun two(c: Cart): Int = c.sum()\n"
                             "fun low(p: Purse): Int = p.sum()\n"},
          {"com/shop/Till.java", "package com.shop;\n\npublic class Till {\n"
                                 "  public static int open() { return 1; }\n}\n"},
          {"com/gen/Other.java", "package com.gen;\n\nclass Other {}\n"},
          {"com/app/Gen.java", "package com.app;\n\nimport com.gen.Till;\n\nclass Gen {\n"
                               "  int a() { return com.shop.Till.open(); }\n}\n"},
          {"com/app/Whole.java", "package com.app;\n\nimport com.shop.Till;\n\nclass Whole {\n"
                                 "  int a() { return com.shop.Till.open(); }\n}\n"}});
    EXPECT_EQ(sites("com/shop/Cart.kt:Cart.total"), (Lines{"com/app/Use.kt:5", "com/app/Use.kt:8"}))
        << "no code writes the bare name of an extension";
    EXPECT_EQ(sites("com/shop/Cart.kt:Cart.sum"), (Lines{"com/app/Use.kt:6?", "com/app/Use.kt:9"}));
    EXPECT_EQ(sites("com/shop/Till.java:Till"),
              (Lines{"com/app/Gen.java:3?", "com/app/Gen.java:6", "com/app/Whole.java:3",
                     "com/app/Whole.java:6"}));
}

} // namespace
} // namespace ulsp::test
