// A jump from an import: the module's file, the name a module exports, the constructor that
// `new` runs. The index has no reference at the first two.
#include "lsp_navigation_fixture.hpp"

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
        LspNavigation::SetUp();
        open(uri("src/use.ts"), slurp(repo() / "src/use.ts"), "typescript");
        open(uri("src/barrel.ts"), slurp(repo() / "src/barrel.ts"), "typescript");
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
    // `new all.Till()`: the index reads a member there.
    EXPECT_EQ(jump(6, "Till"), (Locs{{"src/till.ts", 0, 13}}));
    EXPECT_EQ(jump(1, "Drawer"), (Locs{{"src/till.ts", 3, 13}}));
}

} // namespace
} // namespace ulsp::test
