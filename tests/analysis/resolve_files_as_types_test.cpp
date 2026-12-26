// A name can mean a whole file: a crate, a module that is imported whole. That has no row of its
// own, so it is the type of nothing and the base of nothing, and to ask it for members reads past
// the end of its table: `use tt;` with `tt.delimiter.open` in rust-analyzer.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// The edges of `files`, whatever they are: that there are any says that all were read.
std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

Files crates(const std::string& uses) {
    const auto manifest = [](const std::string& name, const std::string& more) {
        return "[package]\nname = \"" + name + "\"\nversion = \"0.1.0\"\nedition = \"2021\"\n" +
               more;
    };
    return {{"Cargo.toml", "[workspace]\nmembers = [\"tt\", \"app\"]\n"},
            {"tt/Cargo.toml", manifest("tt", "")},
            {"tt/src/lib.rs", "pub fn go() {}\n"},
            {"app/Cargo.toml", manifest("app", "[dependencies]\ntt = { path = \"../tt\" }\n")},
            {"app/src/lib.rs", uses + "fn sure() { tt::go(); }\n"}};
}

TEST(FilesAsTypes, ACrateHasNoFields) {
    for (const std::string uses :
         {"use tt;\nfn f() { tt.delimiter.open; }\n",
          "pub use tt;\nfn f(tt: u8) { tt.delimiter.open; }\n",
          "use tt;\nfn f() { tt.delimiter.open.cover(tt.delimiter.close); }\n"}) {
        const auto found = edges(crates(uses));
        EXPECT_NE(found.find("app/src/lib.rs:sure -calls[resolved]-> tt/src/lib.rs:go"),
                  std::string::npos)
            << uses << found;
        // `tt` alone may mean the crate, and nothing in it is meant by what follows.
        EXPECT_EQ(found.find("-> tt/src/lib.rs:"), found.rfind("-> tt/src/lib.rs:"))
            << uses << found;
    }
}

struct Module {
    std::string test;
    std::string file;
    std::string text;
    std::string uses; // each asks a file for what a type has
};

class ModulesAsTypes : public testing::TestWithParam<Module> {};

TEST_P(ModulesAsTypes, HaveNoMembersAndAreNoBase) {
    const auto& c = GetParam();
    const auto dot = c.file.rfind('.');
    const auto found = edges({{c.file, c.text},
                              {"pkg/__init__.py", ""},
                              {"index.ts", "export * as mod from './pkg/mod';\n"},
                              {"use" + c.file.substr(dot), c.uses}});
    const auto certain = " -calls[resolved]-> " + c.file + ":go";
    EXPECT_NE(found.find(":sure" + certain), std::string::npos) << found;
    for (const std::string caller : {":A.run", ":B.run", ":f"}) {
        EXPECT_EQ(found.find(caller + certain), std::string::npos) << caller << "\n" << found;
    }
}

INSTANTIATE_TEST_SUITE_P(
    Languages, ModulesAsTypes,
    testing::Values(Module{"PythonBase", "pkg/mod.py", "def go(): ...\n",
                           "import pkg.mod\nimport pkg\nfrom pkg import mod\n\n\n"
                           "class A(pkg.mod):\n    def run(self):\n        self.go()\n\n\n"
                           "class B(mod):\n    def run(self):\n        self.go()\n"
                           "        super().go()\n\n\n"
                           "def f(x: pkg.mod):\n    x.go()\n    pkg.mod.deep.go()\n\n\n"
                           "def sure():\n    mod.go()\n"},
                    Module{"TypeScriptNamespace", "pkg/mod.ts", "export function go() {}\n",
                           "import * as all from './index';\nimport { mod } from './index';\n"
                           "import { go } from './pkg/mod';\n"
                           "class A extends all.mod { run() { this.go(); super.go(); } }\n"
                           "class B extends mod { run() { this.go(); } }\n"
                           "function f(x: all.mod, y: mod) { x.go(); y.go(); all.mod.deep.go(); }\n"
                           "function sure() { go(); }\n"}),
    [](const auto& test) { return test.param.test; });

} // namespace
