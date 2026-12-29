// What a spec has to start with to be a library's (engine/src/index/workspace_words.hpp).
#include "index/workspace_words.hpp"
#include "name_uses_fixture.hpp"

#include <cstddef>
#include <set>
#include <string>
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

} // namespace
} // namespace ulsp::test
