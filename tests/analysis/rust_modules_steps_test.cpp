// What a path costs through a module that is written many times, in steps (steps.hpp): each may be
// meant, and whether another is of the same place was asked of all of them for each. And through
// one where many macros are called, each of which may write the name.
#include "project.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;

/// `n` times `mod a`, inline or each in a file of its own, and what `body` calls through it.
void grows_with_its_modules(bool files, const std::string& body) {
    const auto cost = [&](int n) {
        std::map<std::string, std::string> project{
            {"Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n"}};
        auto& lib = project["src/lib.rs"];
        for (int i = 0; i < n; ++i) {
            const auto number = std::to_string(i);
            const std::string item = "pub fn f" + number + "() {}\n";
            if (files) {
                lib += "#[path = \"a" + number + ".rs\"]\npub mod a;\n";
                project["src/a" + number + ".rs"] = item;
            } else {
                lib += "pub mod a { " + item + " }\n";
            }
        }
        lib += body;
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        const auto steps = ulsp::test::steps_of([&] { test::load(g, project); });
        EXPECT_NE(test::reference_edges(g).find("src/lib.rs:run -calls"), std::string::npos);
        return steps;
    };
    EXPECT_LE(ulsp::test::growth(cost, 60), ulsp::test::linear);
}

/// `one(i)` for each `i` below `n`, after `macros`, and `n` functions of a module `all`.
void grows_with_its_items(const std::string& macros,
                          const std::function<std::string(const std::string&)>& one) {
    const auto cost = [&](int n) {
        std::string all;
        std::string items;
        for (int i = 0; i < n; ++i) {
            const auto number = std::to_string(i);
            all.append("pub fn f").append(number).append("() {}\n");
            items += one(number);
        }
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        const auto steps = ulsp::test::steps_of([&] {
            test::load(g, {{"Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n"},
                           {"src/lib.rs", macros + "pub mod all;\n" + items},
                           {"src/all.rs", all}});
        });
        const auto last = "-calls[resolved]-> src/all.rs:f" + std::to_string(n - 1) + "\n";
        const auto found = test::reference_edges(g);
        EXPECT_NE(found.find(last), std::string::npos) << found.substr(0, 2000);
        return steps;
    };
    EXPECT_LE(ulsp::test::growth(cost, 60), ulsp::test::linear);
}

const std::string kInert = "macro_rules! tell { () => {} }\n";
const std::string kNet =
    "macro_rules! cfg_net { ($($i:item)*) => { $( #[cfg(feature = \"net\")] $i )* } }\n";

TEST(RustItemCallSteps, OfManyUsesBesideManyCalls) {
    grows_with_its_items(kInert, [](const std::string& i) {
        return "#[cfg(unix)]\nuse all::f" + i + ";\ntell!();\nfn run" + i + "() { f" + i + "() }\n";
    });
}

TEST(RustItemCallSteps, OfManyUsesThatAMacroIsGiven) {
    grows_with_its_items(kNet, [](const std::string& i) {
        return "cfg_net! { use all::f" + i + "; }\nfn run" + i + "() { f" + i + "() }\n";
    });
}

TEST(RustItemCallSteps, OfManyModulesWithACallEach) {
    grows_with_its_items(kInert, [](const std::string& i) {
        return "mod m" + i + " {\n#[cfg(unix)]\nuse crate::all::f" + i +
               ";\ntell!();\nfn run() { f" + i + "() }\n}\n";
    });
}

// Whether a module that is written twice may have a name by a glob is asked of its own uses: what
// one more such module adds does not grow with those of another in the file.
TEST(RustItemCallSteps, AModuleIsNotAskedOfTheUsesOfAnother) {
    const auto cost = [](int uses, int modules) {
        std::string lib = "mod other {\n";
        for (int i = 0; i < uses; ++i) {
            lib.append("use std::n").append(std::to_string(i)).append(";\n");
        }
        lib += "}\n";
        for (int i = 0; i < modules; ++i) {
            const auto m = "m" + std::to_string(i);
            for (const std::string os : {"unix", "windows"}) {
                lib.append("#[cfg(").append(os).append(")]\nmod ").append(m);
                lib.append(" { pub fn f() {} }\n");
            }
            lib.append("fn run_").append(m).append("() { ").append(m).append("::gone(); }\n");
        }
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        return ulsp::test::steps_of([&] {
            test::load(g, {{"Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n"},
                           {"src/lib.rs", lib}});
        });
    };
    const auto added = [&](int uses) { return cost(uses, 200) - cost(uses, 100); };
    const auto alone = added(0);
    const auto beside_many = added(4000);
    EXPECT_GT(alone, 0U);
    EXPECT_LE(2 * beside_many, 3 * alone)
        << "100 more modules: " << alone << " steps alone, " << beside_many << " beside 4000 uses";
}

// `mod a` twice, and what either has may be in the other by a glob: its uses are read once.
TEST(RustItemCallSteps, OfManyNamesOfAModuleOfManyUses) {
    const std::string a = "pub mod a { pub use crate::all::*; }\n";
    grows_with_its_items("#[cfg(unix)]\n" + a + "#[cfg(windows)]\n" + a, [](const std::string& i) {
        std::string out;
        for (const std::string as : {"g", "h", "k", "l", "m", "n"}) {
            out.append("use all::f").append(i).append(" as ").append(as).append(i).append(";\n");
        }
        return out + "fn run" + i + "() { a::f" + i + "() }\n";
    });
}

TEST(RustModuleSteps, OfAPathThroughManyInlineOnes) {
    grows_with_its_modules(false, "fn run() { a::f1() }\n");
}

TEST(RustModuleSteps, OfAPathThroughManyFiles) {
    grows_with_its_modules(true, "fn run() { a::f1() }\n");
}

TEST(RustModuleSteps, OfAGlobOfMany) {
    grows_with_its_modules(false, "use a::*;\nfn run() { f1() }\n");
}

} // namespace
