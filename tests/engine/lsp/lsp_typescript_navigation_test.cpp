#include "lsp_navigation_fixture.hpp"

namespace ulsp::test {
namespace {

class LspTypescriptImports : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "src/review-lib.ts", "export class Widget {}\n");
        spit(repo() / "src/review-local.ts", "import { Widget } from './review-lib';\n"
                                             "namespace Scoped {\n"
                                             "  class Widget {}\n"
                                             "  function test(value: Widget) { return value; }\n"
                                             "}\n"
                                             "function outside(value: Widget) { return value; }\n");
        spit(repo() / "src/review-comment.ts",
             "import /* note */ { Widget as Alias } from './review-barrel';\n"
             "function test(value: Alias) { return value; }\n");
        spit(repo() / "src/review-barrel.ts",
             "export /* note */ { Widget } from './review-lib';\n");
        spit(repo() / "src/review-local-default.ts",
             "class LocalWidget {}\nexport default LocalWidget;\n");
        spit(repo() / "src/review-forwarded-default.ts",
             "import { Widget as Alias } from './review-lib';\n"
             "export default /* note */ Alias;\n");
        spit(repo() / "src/review-default.ts",
             "import Local from './review-local-default';\n"
             "import Forwarded from './review-forwarded-default';\n"
             "function local(value: Local) { return value; }\n"
             "function forwarded(value: Forwarded) { return value; }\n");
        spit(repo() / "src/review-alias.ts",
             "namespace Inner { export class Widget {} }\n"
             "namespace Outer {\n"
             "  export namespace Inner { export class Widget {} }\n"
             "  import Alias = Inner;\n"
             "  export namespace Consumer {\n"
             "    namespace Inner { export class Widget {} }\n"
             "    function test(value: Alias.Widget) { return value; }\n"
             "  }\n"
             "}\n");
        spit(repo() / "src/review-runner.ts",
             "import { Widget } from './review-lib';\n"
             "check('a', () => {\n  const check = (n: number) => n;\n  check(1);\n});\n"
             "check('b', async function run() {\n  run();\n});\nrun();\n");
        LspNavigation::SetUp();
        for (const auto* path :
             {"src/review-local.ts", "src/review-comment.ts", "src/review-default.ts",
              "src/review-alias.ts", "src/review-runner.ts"}) {
            open(uri(path), slurp(repo() / path), "typescript");
        }
    }

    void expect_type(const std::string& path, std::uint32_t line, std::uint32_t column,
                     const Loc& target) {
        const auto source = uri(path);
        const Reply r = request("textDocument/typeDefinition", at(source, line, column));
        ASSERT_EQ(r.error(), 0) << r.message();
        EXPECT_EQ(locations(r), std::vector<Loc>{target}) << dump(r);
    }
};

TEST_F(LspTypescriptImports, NamespaceLocalTypeShadowsImportOnlyInsideNamespace) {
    expect_type("src/review-local.ts", 3, 40, {"src/review-local.ts", 2, 8});
    expect_type("src/review-local.ts", 5, 42, {"src/review-lib.ts", 0, 13});
}

TEST_F(LspTypescriptImports, CommentsBeforeImportAndReexportClausesAreIgnored) {
    expect_type("src/review-comment.ts", 1, 39, {"src/review-lib.ts", 0, 13});
}

TEST_F(LspTypescriptImports, DefaultExportIdentifierFindsLocalAndImportedTypes) {
    expect_type("src/review-default.ts", 2, 39, {"src/review-local-default.ts", 0, 6});
    expect_type("src/review-default.ts", 3, 47, {"src/review-lib.ts", 0, 13});
}

TEST_F(LspTypescriptImports, NestedAliasResolvesInItsDeclarationScope) {
    expect_type("src/review-alias.ts", 6, 50, {"src/review-alias.ts", 2, 40});
}

// `check` around the callback is the test runner's, which no file here declares.
TEST_F(LspTypescriptImports, WhatACallbackHasForItselfIsSeenInItAlone) {
    const auto source = uri("src/review-runner.ts");
    const auto found = [&](std::uint32_t line, std::uint32_t column) {
        const Reply r = request("textDocument/definition", at(source, line, column));
        EXPECT_EQ(r.error(), 0) << r.message();
        return r.result().is_null() ? std::vector<Loc>{} : locations(r);
    };
    EXPECT_EQ(found(3, 2), (std::vector<Loc>{{"src/review-runner.ts", 2, 8}}));
    EXPECT_EQ(found(6, 2), (std::vector<Loc>{{"src/review-runner.ts", 5, 25}}));
    for (const auto& [line, column] : {std::pair{1U, 0U}, std::pair{5U, 0U}, std::pair{8U, 0U}}) {
        EXPECT_EQ(found(line, column), std::vector<Loc>{}) << line;
    }
}

} // namespace
} // namespace ulsp::test
