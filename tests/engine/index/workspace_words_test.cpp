// What a spec has to start with to be a library's (engine/src/index/workspace_words.hpp).
#include "index/workspace_words.hpp"
#include "name_uses_fixture.hpp"

#include <cstddef>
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

} // namespace
} // namespace ulsp::test
