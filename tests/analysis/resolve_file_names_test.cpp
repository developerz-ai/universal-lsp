// The names a file gives at its top without a definition of their own kind: by a pattern, by
// `require`, for others to import. A function's use of one is a use of it, and the place that
// declares it is none (plugins/javascript/queries/facts.scm, collector_locals.cpp).
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class FileNames : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(FileNames, AreReadWhereTheyAreUsed) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase used(const char* what, const std::string& path, const std::string& text,
              const std::string& to, const std::string& expected = "certain") {
    return {what,
            {{"store.js", "export const shared = 1;\n"}, {path, text}},
            path + ":run",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Used, FileNames,
    ::testing::Values(
        used("JavaScript: taken by require", "use.js",
             "const { shared } = require('./store.js');\nfunction run() { return shared; }\n",
             "store.js:shared"),
        used("JavaScript: a pattern's", "use.js",
             "const { size, name: called } = pick();\nfunction run() { return called; }\n",
             "use.js:called"),
        used("TypeScript: a pattern's", "use.ts",
             "const { size } = pick();\nfunction run() { return size; }\n", "use.ts:size"),
        used("TSX: a pattern's", "use.tsx",
             "const { size } = pick();\nfunction run() { return <b>{size}</b>; }\n",
             "use.tsx:size"),
        used("JavaScript: a parameter of the name", "use.js",
             "const { size } = pick();\nfunction run(size) { return size; }\n", "use.js:size",
             "none"),
        used("JavaScript: the function's own pattern", "use.js",
             "const { size } = pick();\n"
             "function run() { const { size } = pick(); return size; }\n",
             "use.js:size", "none")));

EdgeCase declared(const char* what, const std::string& path, const std::string& text,
                  const std::string& name) {
    return {what, {{path, text}}, path, path + ":" + name, "none"};
}

INSTANTIATE_TEST_SUITE_P(
    Declared, FileNames,
    ::testing::Values(
        declared("JavaScript: the name an export gives", "a.js",
                 "const help = 1;\nfunction helper() {}\nexport { helper as help };\n", "help"),
        declared("JavaScript: a pattern's default", "a.js", "const [size = 1] = pick();\n", "size"),
        declared("JavaScript: a var given twice", "a.js",
                 "var size = 1;\nvar [size = 2] = pick();\n", "size"),
        declared("TypeScript: a pattern's default", "a.ts", "const { k: size = 1 } = pick();\n",
                 "size"),
        declared("Lua: a local before its value", "a.lua", "local later\nlater = function() end\n",
                 "later")));

} // namespace
