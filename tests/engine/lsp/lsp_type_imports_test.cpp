#include "lsp_fixture.hpp"

namespace ulsp::test {
namespace {

class LspTypeImports : public LspFixture {
protected:
    void module(const std::string& spec, std::string_view type = "Widget") {
        spit(repo() / "src/use.ts", "import * as pkg from '" + spec +
                                        "';\nfunction use(value: pkg." + std::string(type) +
                                        ") { return value; }\n");
    }

    void expect_target(std::string_view path, std::string_view file, unsigned line, unsigned column,
                       std::string_view language) {
        const auto source = uri(std::string(file));
        open(source, slurp(repo() / file), std::string(language));
        expect_location(path, source, line, column);
    }

    void expect_location(std::string_view path, const std::string& source, unsigned line,
                         unsigned column) {
        const auto reply = request("textDocument/typeDefinition", at(source, line, column));
        ASSERT_EQ(reply.error(), 0) << reply.message();
        const auto locations = reply.result().elements();
        ASSERT_EQ(locations.size(), 1U);
        EXPECT_EQ(locations.front().require("uri").as_string(), uri(std::string(path)));
    }
};

TEST_F(LspTypeImports, UsesConfiguredModulePaths) {
    spit(repo() / "tsconfig.json", R"({"compilerOptions":{"paths":{"@lib/*":["./src/*"]}}})");
    spit(repo() / "src/actual.ts", "export class Widget {}\n");
    module("@lib/actual");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/use.ts", 1, 42, "typescript");
}

TEST_F(LspTypeImports, TraversesLongAndCyclicBarrels) {
    for (unsigned i = 0; i < 12; ++i) {
        auto source = "export * from './b" + std::to_string(i + 1) + "';\n";
        if (i == 3) {
            source += "export * from './b1';\n";
        }
        spit(repo() / ("src/b" + std::to_string(i) + ".ts"), source);
    }
    spit(repo() / "src/b12.ts", "export class Widget {}\n");
    module("./b0");
    start();
    settle_index();

    expect_target("src/b12.ts", "src/use.ts", 1, 42, "typescript");
}

TEST_F(LspTypeImports, SkipsAPrivateDeclarationInABarrel) {
    spit(repo() / "src/barrel.ts", "class Widget {}\nexport * from './actual';\n");
    spit(repo() / "src/actual.ts", "export class Widget {}\n");
    module("./barrel");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/use.ts", 1, 42, "typescript");
}

TEST_F(LspTypeImports, DefaultClassNameDoesNotHideANamedReexport) {
    spit(repo() / "src/barrel.ts", "export default class Widget {}\nexport * from './actual';\n");
    spit(repo() / "src/actual.ts", "export class Widget {}\n");
    module("./barrel");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/use.ts", 1, 42, "typescript");
}

TEST_F(LspTypeImports, FollowsARenamedReexportToTheDeclaredType) {
    spit(repo() / "src/barrel.ts", "export { Inner as Widget } from './actual';\n");
    spit(repo() / "src/actual.ts", "export class Inner {}\n");
    module("./barrel");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/use.ts", 1, 42, "typescript");
}

TEST_F(LspTypeImports, UsesTheJavaImportFromTheUnsavedBuffer) {
    spit(repo() / "jvm/a/Widget.java", "package a; public class Widget {}\n");
    spit(repo() / "jvm/b/Widget.java", "package b; public class Widget {}\n");
    spit(repo() / "jvm/Use.java", "import a.Widget;\n"
                                  "class Use { void use(Widget value) { value.toString(); } }\n");
    start();
    settle_index();

    const auto source = uri("jvm/Use.java");
    open(source,
         "import b.Widget;\n"
         "class Use { void use(Widget value) { value.toString(); } }\n",
         "java");
    expect_location("jvm/b/Widget.java", source, 1, 38);
}

} // namespace
} // namespace ulsp::test
