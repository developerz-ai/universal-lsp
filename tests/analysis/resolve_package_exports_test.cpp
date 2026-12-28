// What a package's files are called from outside: `exports` of its package.json, whose conditions
// a tree of sources names its own of (`"@acme/source": "./src/index.ts"`), for the built files are
// not in it.
#include "edge_cases.hpp"

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PackageExports : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PackageExports, NameTheirFiles) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kSource = R"({"compilerOptions": {"customConditions": ["@acme/source"]}})";
const std::string kNow = "export const now = () => 1;\n";

/// `use.ts` imports `now` of `spec`, a file of the package `clock` with these `exports`.
EdgeCase exported(const char* what, const std::string& exports, const std::string& spec,
                  const std::vector<std::string>& files, const std::string& to,
                  const std::string& tsconfig = kSource) {
    std::map<std::string, std::string> all{
        {"tsconfig.json", tsconfig},
        {"clock/package.json",
         R"({"name": "@acme/clock", "main": "./dist/main.js", )" + exports + "}"},
        {"app/use.ts", "import { now } from '" + spec + "';\nexport const run = () => now();\n"}};
    for (const auto& file : files) {
        all["clock/" + file] = kNow;
    }
    return {what, all, "app/use.ts:run", "clock/" + to + ":now", "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    TypeScript, PackageExports,
    ::testing::Values(
        exported("a condition of the project",
                 R"("exports": {"./v4": {"@acme/source": "./src/v4/index.ts",
                     "types": "./v4/index.d.cts", "import": "./v4/index.js"}})",
                 "@acme/clock/v4", {"src/v4/index.ts"}, "src/v4/index.ts"),
        exported("before a built file that is there",
                 R"("exports": {".": {"import": "./lib/index.js", "@acme/source": "./code/a.ts"}})",
                 "@acme/clock", {"code/a.ts", "lib/index.js"}, "code/a.ts"),
        exported("any file by its name",
                 R"("exports": {"./*": {"@acme/source": "./src/*.js",
                     "types": "./dist/types/src/*.d.ts", "default": "./dist/prod/index.js"}})",
                 "@acme/clock/types", {"src/index.ts", "src/types.ts"}, "src/types.ts"),
        exported("a condition in another",
                 R"("exports": {".": {"import": {"@acme/source": "./code/a.ts",
                     "default": "./dist/index.js"}}})",
                 "@acme/clock", {"code/a.ts"}, "code/a.ts"),
        exported("a condition that no tsconfig read here has",
                 R"("exports": {"./v4": {"acme-src": "./code/v4.ts", "default": "./v4.js"}})",
                 "@acme/clock/v4", {"code/v4.ts"}, "code/v4.ts", "{}"),
        exported("its source before another platform's",
                 R"("exports": {".": {"browser": "./web.ts", "default": "./dist/index.js"}})",
                 "@acme/clock", {"web.ts", "src/index.ts"}, "src/index.ts"),
        exported("the longest pattern, wherever it is written",
                 R"("exports": {"./*": "./src/*.ts", "./sub/*": "./other/*.ts"})",
                 "@acme/clock/sub/a", {"src/sub/a.ts", "other/a.ts"}, "other/a.ts"),
        exported("a name before a pattern",
                 R"("exports": {"./*": "./src/*.ts", "./sub/a": "./other/a.ts"})",
                 "@acme/clock/sub/a", {"src/sub/a.ts", "other/a.ts"}, "other/a.ts")));

// `extends`: what the nearest tsconfig does not say, the one it is built on does.
INSTANTIATE_TEST_SUITE_P(Extended, PackageExports,
                         ::testing::Values(EdgeCase{
                             "the conditions of the base",
                             {{"tsconfig.json", kSource},
                              {"app/tsconfig.json", R"({"extends": "../tsconfig.json"})"},
                              {"clock/package.json", R"({"name": "clock", "exports": {
             "import": "./lib/index.js", "@acme/source": "./code/a.ts"}})"},
                              {"clock/code/a.ts", kNow},
                              {"clock/lib/index.js", kNow},
                              {"app/use.ts",
                               "import { now } from 'clock';\nexport const run = () => now();\n"}},
                             "app/use.ts:run",
                             "clock/code/a.ts:now",
                             "certain"}));

INSTANTIATE_TEST_SUITE_P(Imports, PackageExports,
                         ::testing::Values(EdgeCase{
                             "of the package itself",
                             {{"tsconfig.json", kSource},
                              {"package.json", R"({"name": "clock", "imports": {
             "#now": {"@acme/source": "./code/a.ts", "default": "./lib/a.js"}}})"},
                              {"code/a.ts", kNow},
                              {"lib/a.js", kNow},
                              {"use.ts",
                               "import { now } from '#now';\nexport const run = () => now();\n"}},
                             "use.ts:run",
                             "code/a.ts:now",
                             "certain"}));

} // namespace
