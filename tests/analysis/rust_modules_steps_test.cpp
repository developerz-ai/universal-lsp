// What a path costs through a module that is written many times, in steps (steps.hpp): each may be
// meant, and whether another is of the same place was asked of all of them for each.
#include "project.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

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
