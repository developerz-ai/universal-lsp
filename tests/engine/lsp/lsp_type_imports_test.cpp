#include "lsp_fixture.hpp"

#include <optional>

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
                       std::string_view language,
                       std::optional<unsigned> target_line = std::nullopt) {
        const auto source = uri(std::string(file));
        open(source, slurp(repo() / file), std::string(language));
        expect_location(path, source, line, column, target_line);
    }

    void expect_location(std::string_view path, const std::string& source, unsigned line,
                         unsigned column, std::optional<unsigned> target_line = std::nullopt) {
        const auto reply = request("textDocument/typeDefinition", at(source, line, column));
        ASSERT_EQ(reply.error(), 0) << reply.message();
        const auto locations = reply.result().elements();
        ASSERT_EQ(locations.size(), 1U);
        EXPECT_EQ(locations.front().require("uri").as_string(), uri(std::string(path)));
        if (target_line) {
            const auto start = locations.front().require("range").require("start");
            EXPECT_EQ(start.require("line").as_uint32(), *target_line);
        }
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

TEST_F(LspTypeImports, TypeScriptPrefersTheSourceTypeToEmittedJavaScript) {
    spit(repo() / "src/actual.ts", "export interface Widget {}\n");
    spit(repo() / "src/actual.js", "export const runtime = 1;\n");
    module("./actual.js");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/use.ts", 1, 42, "typescript");
}

TEST_F(LspTypeImports, TheMostSpecificProjectAliasWins) {
    spit(repo() / "tsconfig.json",
         R"({"compilerOptions":{"paths":{"@lib/*":["./wrong/*"],"@lib/shared/*":["./src/*"]}}})");
    spit(repo() / "wrong/shared/actual.ts", "export class Widget {}\n");
    spit(repo() / "src/actual.ts", "export class Widget {}\n");
    module("@lib/shared/actual");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/use.ts", 1, 42, "typescript");
}

TEST_F(LspTypeImports, FollowsAnImportedBindingExportedByABarrel) {
    spit(repo() / "src/actual.ts", "export interface Thing {}\n");
    spit(repo() / "src/barrel.ts", "import { Thing as Local } from './actual';\n"
                                   "export { Local as Widget };\n");
    module("./barrel");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/use.ts", 1, 42, "typescript");
}

TEST_F(LspTypeImports, ResolvesAnUnqualifiedNamedImportAlias) {
    spit(repo() / "src/actual.ts", "export interface Widget {}\n");
    spit(repo() / "src/use.ts", "import { Widget as Alias } from './actual';\n"
                                "function use(value: Alias) { return value; }\n");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/use.ts", 1, 37, "typescript");
}

TEST_F(LspTypeImports, ResolvesAnUnqualifiedDefaultImportAlias) {
    spit(repo() / "src/actual.ts", "export default class Widget {}\n");
    spit(repo() / "src/use.ts", "import Alias from './actual';\n"
                                "function use(value: Alias) { return value; }\n");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/use.ts", 1, 37, "typescript");
}

TEST_F(LspTypeImports, ResolvesAnAnonymousDefaultClassDirectlyAndThroughABarrel) {
    spit(repo() / "src/actual.ts", "// The module's public class.\nexport default class {}\n");
    spit(repo() / "src/barrel.ts", "export { default as Widget } from './actual';\n");
    spit(repo() / "src/direct.ts", "import Alias from './actual';\n"
                                   "function use(value: Alias) { return value; }\n");
    module("./barrel");
    start();
    settle_index();

    expect_target("src/actual.ts", "src/direct.ts", 1, 37, "typescript", 1);
    expect_target("src/actual.ts", "src/use.ts", 1, 42, "typescript", 1);
}

TEST_F(LspTypeImports, ResolvesNestedJavaImportsByTheirDeclaredPackage) {
    spit(repo() / "jvm/unrelated/Outer.java",
         "package a; public class Outer { public static class Widget {} }\n");
    spit(repo() / "jvm/a/Outer.java",
         "package wrong; public class Outer { public static class Widget {} }\n");
    spit(repo() / "jvm/Use.java", "import a.Outer.Widget;\n"
                                  "class Use { void use(Widget value) { value.toString(); } }\n");
    start();
    settle_index();

    expect_target("jvm/unrelated/Outer.java", "jvm/Use.java", 1, 38, "java");
}

TEST_F(LspTypeImports, AnOpenJvmBufferCanMoveToTheImportedPackage) {
    spit(repo() / "jvm/Widget.java", "package before; public class Widget {}\n");
    spit(repo() / "jvm/Use.java", "import after.Widget;\n"
                                  "class Use { void use(Widget value) { value.toString(); } }\n");
    start();
    settle_index();

    const auto source = uri("jvm/Use.java");
    const auto target = uri("jvm/Widget.java");
    open(target, "package after; public class Widget {}\n", "java");
    ASSERT_EQ(
        request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + target + R"("}})")
            .error(),
        0);
    open(source,
         "import after.Widget;\n"
         "class Use { void use(Widget value) { value.toString(); } }\n",
         "java");
    expect_location("jvm/Widget.java", source, 1, 38);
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

TEST_F(LspTypeImports, ResolvesPackageQualifiedNestedJavaType) {
    spit(repo() / "jvm/Decoy.java", "package b; class Outer { public static class Widget {} }\n");
    spit(repo() / "jvm/Outer.java",
         "package a; public class Outer { public static class Widget {} }\n");
    spit(repo() / "jvm/Use.java",
         "class Use { void use(a.Outer.Widget value) { value.toString(); } }\n");
    start();
    settle_index();

    expect_target("jvm/Outer.java", "jvm/Use.java", 0, 46, "java");
}

TEST_F(LspTypeImports, ResolvesNestedTypeThroughImportedOuter) {
    spit(repo() / "jvm/Decoy.java", "package b; class Outer { public static class Widget {} }\n");
    spit(repo() / "jvm/Outer.java",
         "package a; public class Outer { public static class Widget {} }\n");
    spit(repo() / "jvm/Use.java",
         "import a.Outer;\n"
         "class Use { void use(Outer.Widget value) { value.toString(); } }\n");
    start();
    settle_index();

    expect_target("jvm/Outer.java", "jvm/Use.java", 1, 44, "java");
}

TEST_F(LspTypeImports, ResolvesOnlyVisibleGradleSourceSets) {
    constexpr auto local = "app/src/main/java/p/Widget.java";
    constexpr auto sibling = "other/src/main/java/p/Widget.java";
    constexpr auto source = "app/src/test/java/q/Use.java";
    constexpr auto declaration = "package p; public class Widget {}\n";
    spit(repo() / local, declaration);
    spit(repo() / sibling, declaration);
    spit(repo() / source, "package q;\n"
                          "import p.Widget;\n"
                          "class Use { void use(Widget value) { value.toString(); } }\n");
    start();
    settle_index();

    expect_target(local, source, 2, 38, "java");
    open(uri(sibling), declaration, "java");
    expect_location(local, uri(source), 2, 38);
}

} // namespace
} // namespace ulsp::test
