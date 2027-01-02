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

/// The tsconfig of a project that names `conditions`.
std::string met(const std::string& conditions) {
    return R"({"compilerOptions": {"customConditions": [)" + conditions + "]}}";
}

const std::string kSource = met(R"("@acme/source")");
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
        exported("every star of its file", R"("exports": {"./*": "./src/*/*.ts"})",
                 "@acme/clock/till", {"src/till/till.ts"}, "src/till/till.ts"),
        exported("nothing written after its default",
                 R"("exports": {".": {"default": "./all.ts", "import": "./esm.ts"}})",
                 "@acme/clock", {"all.ts", "esm.ts"}, "all.ts"),
        exported("what is written after a default that names no file for it",
                 R"("exports": {".": {"default": {"browser": "./web.ts"}, "import": "./esm.ts"}})",
                 "@acme/clock", {"web.ts", "esm.ts"}, "esm.ts"),
        exported("a default that names its file, before what is written after it",
                 R"("exports": {".": {"default": {"browser": "./web.ts"}, "dev": "./dev.ts"}})",
                 "@acme/clock", {"web.ts", "dev.ts"}, "web.ts", met(R"("browser", "dev")")),
        exported("a condition of the project, before an import that is written after it",
                 R"("exports": {".": {"default": {"browser": "./web.ts"}, "dev": "./dev.ts",
                     "import": {"acme": "./esm.ts"}}})",
                 "@acme/clock", {"web.ts", "dev.ts", "esm.ts"}, "dev.ts", met(R"("dev", "acme")")),
        exported("nothing written after a default in its default",
                 R"("exports": {".": {"default": {"browser": "./web.ts", "default": "./all.ts"},
                     "import": "./esm.ts"}})",
                 "@acme/clock", {"web.ts", "all.ts", "esm.ts"}, "all.ts"),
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
                 "@acme/clock/sub/a", {"src/sub/a.ts", "other/a.ts"}, "other/a.ts"),
        exported("a name before a pattern under a condition of the project",
                 R"("exports": {"./*": {"@acme/source": "./src/*.ts"}, "./sub/a": "./other/a.ts"})",
                 "@acme/clock/sub/a", {"src/sub/a.ts", "other/a.ts"}, "other/a.ts"),
        exported("the longest of two patterns that start alike",
                 R"("exports": {"./*": "./*", "./*.js": "./src/*.ts"})", "@acme/clock/a.js",
                 {"a.ts", "src/a.ts"}, "src/a.ts"),
        exported("nothing under a condition written after `default`",
                 R"("exports": {".": {"default": "./all.ts", "@acme/source": "./code/a.ts"}})",
                 "@acme/clock", {"all.ts", "code/a.ts"}, "all.ts")));

/// What `dev` and `browser` mean together, one in the other, for a project that names `conditions`.
EdgeCase nested(const char* what, const std::string& conditions, const std::string& to) {
    return exported(what,
                    R"("exports": {".": {"dev": {"browser": "./web.ts", "default": "./dev.ts"},
                        "default": "./all.ts"}})",
                    "@acme/clock", {"web.ts", "dev.ts", "all.ts"}, to, met(conditions));
}

/// The same where nothing stands under no condition of the package's own.
EdgeCase only_nested(const char* what, const std::string& conditions, const std::string& to) {
    return exported(what,
                    R"("exports": {".": {"dev": {"browser": "./web.ts", "default": "./dev.ts"}}})",
                    "@acme/clock", {"web.ts", "dev.ts"}, to, met(conditions));
}

INSTANTIATE_TEST_SUITE_P(
    Nested, PackageExports,
    ::testing::Values(nested("both", R"("browser", "dev")", "web.ts"),
                      nested("the outer one alone", R"("dev")", "dev.ts"),
                      nested("the inner one alone", R"("browser")", "all.ts"),
                      nested("neither", "", "all.ts"),
                      exported("the first of the file that is met",
                               R"("exports": {".": {"dev": {"default": "./dev.ts",
                                   "browser": "./web.ts"}}})",
                               "@acme/clock", {"web.ts", "dev.ts"}, "dev.ts",
                               met(R"("browser", "dev")")),
                      exported("an outer one is not enough",
                               R"("exports": {".": {"dev": {"browser": "./web.ts"},
                                   "default": "./all.ts"}})",
                               "@acme/clock", {"web.ts", "all.ts"}, "all.ts", met(R"("dev")")),
                      only_nested("no outer one, and the inner", R"("browser")", "web.ts"),
                      only_nested("the fewest that nobody names", "", "dev.ts")));

/// `app/use.ts` imports `now` of `spec`; the tsconfig beside it extends the one above, `base`, and
/// has these `options` of its own.
EdgeCase extended(const char* what, const std::string& base, const std::string& options,
                  const std::string& spec, const std::string& to) {
    return {
        what,
        {{"tsconfig.json", base},
         {"app/tsconfig.json",
          R"({"extends": "../tsconfig.json", "compilerOptions": {)" + options + "}}"},
         {"clock/package.json", R"({"name": "clock", "exports": {
             "import": "./lib/index.js", "@acme/source": "./code/a.ts"}})"},
         {"clock/code/a.ts", kNow},
         {"clock/lib/index.js", kNow},
         {"app/use.ts", "import { now } from '" + spec + "';\nexport const run = () => now();\n"}},
        "app/use.ts:run",
        to + ":now",
        "certain"};
}

// `extends`: what the nearest tsconfig does not say, the one it is built on does.
const std::string kMapped = R"({"compilerOptions": {"paths": {"clock": ["./clock/code/a.ts"]}}})";
INSTANTIATE_TEST_SUITE_P(
    Extended, PackageExports,
    ::testing::Values(extended("the conditions of the base", kSource, "", "clock",
                               "clock/code/a.ts"),
                      extended("none, which it says", kSource, R"("customConditions": [])", "clock",
                               "clock/lib/index.js"),
                      extended("the paths of the base", kMapped, "", "clock", "clock/code/a.ts"),
                      extended("no path, which it says", kMapped, R"("paths": {})", "clock",
                               "clock/lib/index.js")));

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

/// `use.ts` imports `now` of `spec`, which its own package has these `imports` for; `now` is
/// in db.ts and in src/db.ts.
EdgeCase internal(const char* what, const std::string& imports, const std::string& to,
                  const std::string& expected, const std::string& spec = "#db") {
    return {what,
            {{"tsconfig.json", kSource},
             {"package.json", R"({"name": "clock", "imports": {)" + imports + "}}"},
             {"db.ts", kNow},
             {"src/db.ts", kNow},
             {"use.ts", "import { now } from '" + spec + "';\nexport const run = () => now();\n"}},
            "use.ts:run",
            to + ":now",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OrAnotherPackage, PackageExports,
    ::testing::Values(
        internal("a file, under a condition of the project",
                 R"("#db": {"@acme/source": "./db.ts", "default": "db-driver"})", "db.ts",
                 "certain"),
        internal("another package, under a condition of the project",
                 R"("#db": {"@acme/source": "db-driver", "default": "./db.ts"})", "db.ts", "none"),
        internal("another package, where no condition of the file's is met",
                 R"("#db": {"browser": "./db.ts", "default": "db-driver"})", "db.ts", "none"),
        internal("another package, behind a file that is not here",
                 R"("#db": {"@acme/source": "./gen.js", "require": "./db.ts",
                     "default": "db-driver"})",
                 "db.ts", "none"),
        internal("a file, where all that says so is a condition nobody names",
                 R"("#db": {"browser": "./db.ts"})", "db.ts", "certain"),
        internal("another package, before a pattern", R"("#*": "./*.ts", "#db": "db-driver")",
                 "db.ts", "none"),
        internal("a file that is not here, before a pattern",
                 R"("#*": "./*.ts", "#db": "./gen/db.js")", "db.ts", "none"),
        internal("the longest of two patterns that start alike",
                 R"("#*": "./*", "#*.js": "./src/*.ts")", "src/db.ts", "certain", "#db.js")));

/// `from` imports `now` of `spec`, and there are `files` with one each.
EdgeCase directory(const char* what, const std::string& spec,
                   const std::map<std::string, std::string>& packages,
                   const std::vector<std::string>& files, const std::string& to,
                   const std::string& from = "app/use.js") {
    auto all = packages;
    all[from] = "const { now } = require('" + spec + "');\nfunction run() { return now(); }\n";
    for (const auto& file : files) {
        all[file] = "function now() { return 1; }\nmodule.exports = { now };\n";
    }
    return {what, all, from + ":run", to + ":now", "certain"};
}

const std::map<std::string, std::string> kCfg{
    {"app/cfg/package.json", R"({"main": "./settings.js"})"}};
const std::map<std::string, std::string> kWhole{
    {"package.json", R"({"name": "shop", "main": "lib/shop"})"}};

// What stands for a directory its package.json says, as Node and the bundlers have it.
INSTANTIATE_TEST_SUITE_P(
    Directories, PackageExports,
    ::testing::Values(directory("what it names, before the index", "./cfg/", kCfg,
                                {"app/cfg/settings.js", "app/cfg/index.js"}, "app/cfg/settings.js"),
                      directory("without the slash", "./cfg", kCfg,
                                {"app/cfg/settings.js", "app/cfg/index.js"}, "app/cfg/settings.js"),
                      directory("the index, where the file is not here", "./cfg", kCfg,
                                {"app/cfg/index.js"}, "app/cfg/index.js"),
                      directory("a file of that name before the directory", "./cfg", kCfg,
                                {"app/cfg/settings.js", "app/cfg.js"}, "app/cfg.js"),
                      directory("the package around a test", "..", kWhole,
                                {"lib/shop.js", "index.js"}, "lib/shop.js", "test/use.js"),
                      directory("the package that the file stands in", ".", kWhole,
                                {"lib/shop.js", "index.js"}, "lib/shop.js", "use.js"),
                      directory("not that of the directory above", "./cfg",
                                {{"app/package.json", R"({"main": "./far.js"})"}},
                                {"app/far.js", "app/cfg/index.js"}, "app/cfg/index.js")));

} // namespace
