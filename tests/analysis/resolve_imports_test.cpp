// Import resolution that needs project semantics beyond a plugin table: PHP
// `use` through composer.json PSR-4, Kotlin top-level and wildcard imports
// across source roots. Each case pins a wrong edge the resolver once gave, or
// one it must keep giving.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

// PHP `use` names a class through composer's PSR-4 autoload map; the longest
// prefix wins, and a class no rule maps is external, not a guess.
TEST(Resolve, PhpUseResolvesThroughComposerPsr4) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": "src/",
                                         "Acme\\Billing\\": "billing/src/", "": "lib/"}}})"},
                {"src/Shapes/Circle.php", "<?php\nnamespace Acme\\Shapes;\nclass Circle {}\n"},
                {"billing/src/Invoice.php", "<?php\nnamespace Acme\\Billing;\nclass Invoice {}\n"},
                // What the shorter `Acme\` rule would pick: the longer prefix wins.
                {"src/Billing/Invoice.php", "<?php\nnamespace Acme\\Billing;\nclass Invoice {}\n"},
                {"index.php", "<?php\nuse Acme\\Shapes\\Circle;\nuse Acme\\Billing\\Invoice;\n"
                              "new Circle();\nnew Invoice();\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/Shapes/Circle.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> billing/src/Invoice.php"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> src/Billing/Invoice.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(
        g, "index.php -instantiates[resolved]-> src/Shapes/Circle.php:Acme\\Shapes\\Circle"))
        << test::reference_edges(g);
}

// A package's files name each other by the `imports` of its package.json; the nearest one above
// the file counts, and a name that is another package stays outside.
TEST(Resolve, APackagesOwnImportsAreItsFiles) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"package.json", R"({"imports": {"#internal/*": "./wrong/*.ts"}})"},
                   {"wrong/clock.ts", "export const now = () => 2;\n"},
                   {"packages/core/package.json",
                    R"({"name": "@acme/core", "imports": {"#internal/*": "./src/internal/*.ts",
                        "#env": {"node": "./src/env.ts"}, "#dep": "lodash"}})"},
                   {"packages/core/src/internal/clock.ts", "export const now = () => 1;\n"},
                   {"packages/core/src/env.ts", "export const env = {};\n"},
                   {"packages/core/src/use.ts", "import { now } from '#internal/clock';\n"
                                                "import { env } from '#env';\n"
                                                "import { pick } from '#dep';\n"
                                                "export const run = () => pick(now(), env);\n"},
                   {"packages/core/src/pick.ts", "export const pick = () => 1;\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "packages/core/src/use.ts:run -calls[resolved]-> "
                            "packages/core/src/internal/clock.ts:now"))
        << edges;
    EXPECT_TRUE(
        has_edge(g, "packages/core/src/use.ts:run -reads[resolved]-> packages/core/src/env.ts:env"))
        << edges;
    EXPECT_EQ(edges.find("wrong/clock.ts"), std::string::npos) << edges;
    EXPECT_EQ(edges.find("pick.ts"), std::string::npos) << edges;
}

TEST(Resolve, PhpClassAliasesBelongToTheirNamespaceSection) {
    for (const auto* imports : {
             "<?php namespace A { use Lib\\First as T; new T(); }"
             "namespace B { use Lib\\Second as T; new T(); }",
             "<?php namespace A; use Lib\\First as T; new T();"
             "namespace B; use Lib\\Second as T; new T();",
             "<?php namespace A { use Lib\\First as T; function first() { new T(); } }"
             "namespace A { use Lib\\Second as T; function second() { new T(); } }",
         }) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"composer.json", R"({"autoload":{"psr-4":{"Lib\\":"src/"}}})"},
                       {"src/First.php", "<?php namespace Lib; class First {}"},
                       {"src/Second.php", "<?php namespace Lib; class Second {}"},
                       {"use.php", imports}});
        const bool nested = std::string_view(imports).find("function") != std::string_view::npos;
        const auto first = nested ? "A\\first" : "A";
        const auto second = nested ? "A\\second" : "B";
        const auto edges = test::reference_edges(g);
        EXPECT_TRUE(has_edge(g, std::string("use.php:") + first +
                                    " -instantiates[resolved]-> src/First.php:Lib\\First"))
            << edges;
        EXPECT_TRUE(has_edge(g, std::string("use.php:") + second +
                                    " -instantiates[resolved]-> src/Second.php:Lib\\Second"))
            << edges;
    }
}

TEST(Resolve, PhpUseNoRuleMapsIsExternal) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": "src/"}}})"},
                   {"index.php", "<?php\nuse Vendor\\Lib\\Thing;\nnew Thing();\n"}});
    const auto stats = g.resolver().stats();
    EXPECT_EQ(stats.external, 1U);
    EXPECT_EQ(stats.parked, 0U);
}

// A rule whose directory is outside the workspace maps nothing, never the root.
TEST(Resolve, PhpPsr4OutsideTheWorkspaceMapsNothing) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": "/elsewhere/src/"}}})"},
                   {"Circle.php", "<?php\nclass Circle {}\n"},
                   {"index.php", "<?php\nuse Acme\\Circle;\n"}});
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> Circle.php"))
        << test::reference_edges(g);
}

// Sibling composer projects may map the same prefix: the importer's own wins.
TEST(Resolve, PhpPsr4IsTheImportersComposerProject) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a/composer.json", R"({"autoload": {"psr-4": {"App\\": "src/"}}})"},
                   {"b/composer.json", R"({"autoload": {"psr-4": {"App\\": "src/"}}})"},
                   {"a/src/User.php", "<?php\nnamespace App;\nclass User {}\n"},
                   {"b/src/User.php", "<?php\nnamespace App;\nclass User {}\n"},
                   {"b/index.php", "<?php\nuse App\\User;\n"}});
    EXPECT_TRUE(has_edge(g, "b/index.php -imports[resolved]-> b/src/User.php"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "b/index.php -imports[resolved]-> a/src/User.php"))
        << test::reference_edges(g);
}

// `require 'lib\x.php'` is a path, even spelled with backslashes: never a
// PSR-4 class name.
TEST(Resolve, PhpRequireWithBackslashesIsAPath) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"": "src/"}}})"},
                   {"lib/x.php", "<?php\nfunction x() {}\n"},
                   {"index.php", "<?php\nrequire 'lib\\x.php';\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> lib/x.php"))
        << test::reference_edges(g);
}

// A path may start like a `use function`: binding no name, it is a path still.
TEST(Resolve, PhpRequireOfAFileNamedFunctionIsAPath) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"function helpers.php", "<?php\nfunction helper() {}\n"},
                   {"index.php", "<?php\nrequire 'function helpers.php';\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> function helpers.php"))
        << test::reference_edges(g);
}

// The workspace root is a valid PSR-4 directory, also spelled as its absolute
// path. A `use` (it binds a name) goes to PSR-4 only, a `require` (it binds
// none) to the file resolvers only: `use App\User` never takes `App/User.php`
// when composer says `src/`, `require 'bootstrap'` never takes a PSR-4 class.
TEST(Resolve, PhpRootMappingsAndImportForms) {
    CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": ")" +
                                         std::string(test::kFixtureRoot) + R"(", "": "src/"}}})"},
                   {"Circle.php", "<?php\nnamespace Acme;\nclass Circle {}\n"},
                   {"src/bootstrap.php", "<?php\n"},
                   {"src/Cache.php", "<?php\nclass Cache {}\n"},
                   {"Cache.php", "<?php\nclass Cache {}\n"},
                   {"index.php", "<?php\nuse Acme\\Circle;\nuse Cache;\nrequire 'bootstrap';\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> Circle.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/Cache.php"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> Cache.php"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> src/bootstrap.php"))
        << test::reference_edges(g);
}

// `use A, B;` is two imports, each resolved on its own.
TEST(Resolve, PhpUseListsImportEachClass) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"App\\": "src/"}}})"},
                   {"src/A.php", "<?php\nnamespace App;\nclass A {}\n"},
                   {"src/B.php", "<?php\nnamespace App;\nclass B {}\n"},
                   {"index.php", "<?php\nuse App\\A, App\\B as Bee;\nnew A();\nnew Bee();\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/A.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/B.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -instantiates[resolved]-> src/B.php:App\\B"))
        << test::reference_edges(g);
}

// A workspace rooted at `/`: an absolute PSR-4 directory is under it.
TEST(Resolve, PhpPsr4UnderARootWorkspace) {
    CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), "/");
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": "/src"}}})"},
                   {"src/Circle.php", "<?php\nnamespace Acme;\nclass Circle {}\n"},
                   {"index.php", "<?php\nuse Acme\\Circle;\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/Circle.php"))
        << test::reference_edges(g);
}

// `import com.acme.assist` names a top-level function in some file of the
// package, not a file named after it; `a.b.*` keeps its star.
TEST(Resolve, KotlinImportsTopLevelDeclarationsAndWildcards) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/com/acme/Helper.kt", "package com.acme\n\nfun assist() {}\n"},
                   {"src/com/acme/shapes/Circle.kt", "package com.acme.shapes\n\nclass Circle\n"},
                   {"src/app/App.kt", "package app\n\nimport com.acme.assist\n"
                                      "import com.acme.shapes.*\n\n"
                                      "fun main() {\n    assist()\n    Circle()\n}\n"}});
    EXPECT_TRUE(has_edge(g, "src/app/App.kt:main -calls[resolved]-> src/com/acme/Helper.kt:assist"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "src/app/App.kt -imports[resolved]-> src/com/acme/shapes/Circle.kt"))
        << test::reference_edges(g);
}

// A test source set sees its project's main sources: src/test/kotlin is not
// under src/main/kotlin, yet `com.acme.assist` lives there.
TEST(Resolve, KotlinTestSourcesSeeMainSources) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g,
        {{"lib/src/main/kotlin/com/acme/Helper.kt", "package com.acme\n\nfun assist() {}\n"},
         {"lib/src/main/kotlin/com/acme/shapes/Circle.kt",
          "package com.acme.shapes\n\nclass Circle\n"},
         // The test source set declares the same packages: both roots count.
         {"lib/src/test/kotlin/com/acme/TestOnly.kt", "package com.acme\n\nfun testOnly() {}\n"},
         {"lib/src/test/kotlin/com/acme/shapes/Fake.kt", "package com.acme.shapes\n\nclass Fake\n"},
         // Another tree's copy of the package, above the importer's root.
         {"com/acme/shapes/Foreign.kt", "package com.acme.shapes\n\nclass Foreign\n"},
         {"lib/src/test/kotlin/app/AppTest.kt",
          "package app\n\nimport com.acme.assist\nimport com.acme.shapes.*\n\n"
          "fun check() {\n    assist()\n}\n"}});
    EXPECT_TRUE(has_edge(g, "lib/src/test/kotlin/app/AppTest.kt:check -calls[resolved]-> "
                            "lib/src/main/kotlin/com/acme/Helper.kt:assist"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "lib/src/test/kotlin/app/AppTest.kt -imports[resolved]-> "
                            "lib/src/main/kotlin/com/acme/shapes/Circle.kt"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "lib/src/test/kotlin/app/AppTest.kt -imports[resolved]-> "
                            "lib/src/test/kotlin/com/acme/shapes/Fake.kt"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "lib/src/test/kotlin/app/AppTest.kt -imports[resolved]-> "
                             "com/acme/shapes/Foreign.kt"))
        << test::reference_edges(g);
}

// A package only main declares: the test source set imports it from main,
// never from another tree's copy above the project.
TEST(Resolve, KotlinTestSourcesNeverReachAboveTheProject) {
    // The second importer's package itself has a `src` segment: the source set
    // is the leftmost `src/<set>/<kotlin|java>`, not the last `src`.
    for (const std::string importer :
         {"lib/src/test/kotlin/app/AppTest.kt", "lib/src/test/kotlin/com/src/app/AppTest.kt"}) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"lib/src/main/kotlin/com/acme/shapes/Circle.kt",
                        "package com.acme.shapes\n\nclass Circle\n"},
                       {"com/acme/shapes/Foreign.kt", "package com.acme.shapes\n\nclass Foreign\n"},
                       {importer, "package app\n\nimport com.acme.shapes.*\n"}});
        EXPECT_TRUE(has_edge(g, importer + " -imports[resolved]-> "
                                           "lib/src/main/kotlin/com/acme/shapes/Circle.kt"))
            << importer << "\n"
            << test::reference_edges(g);
        EXPECT_FALSE(has_edge(g, importer + " -imports[resolved]-> com/acme/shapes/Foreign.kt"))
            << importer << "\n"
            << test::reference_edges(g);
    }
}

// A source set has a Kotlin and a Java root: a Kotlin test sees the Java test
// helpers of its package. A named class comes from the importer's project
// only, never a sibling project's same-named file.
TEST(Resolve, JvmSourceSetsSpanBothLanguagesAndStayInTheirProject) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"lib/src/main/kotlin/com/acme/Circle.kt", "package com.acme\n\nclass Circle\n"},
                {"other/src/main/kotlin/com/acme/Circle.kt", "package com.acme\n\nclass Circle\n"},
                {"lib/src/test/java/com/acme/shapes/Helper.java",
                 "package com.acme.shapes;\n\nclass Helper {}\n"},
                {"lib/src/test/kotlin/app/AppTest.kt",
                 "package app\n\nimport com.acme.Circle\nimport com.acme.shapes.*\n"}});
    const std::string from = "lib/src/test/kotlin/app/AppTest.kt -imports[resolved]-> ";
    EXPECT_TRUE(has_edge(g, from + "lib/src/main/kotlin/com/acme/Circle.kt"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, from + "other/src/main/kotlin/com/acme/Circle.kt"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, from + "lib/src/test/java/com/acme/shapes/Helper.java"))
        << test::reference_edges(g);
}

// `a.b.*` is package a/b; a file `a/b.kt` (package a) is not it.
TEST(Resolve, JvmPackageWildcardIsTheDirectoryNotASameNamedFile) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/main/kotlin/com/acme/shapes.kt", "package com.acme\n\nfun shapes() {}\n"},
                   {"src/main/kotlin/com/acme/shapes/Circle.kt",
                    "package com.acme.shapes\n\nclass Circle\n"},
                   {"src/main/kotlin/app/App.kt", "package app\n\nimport com.acme.shapes.*\n"}});
    const std::string from = "src/main/kotlin/app/App.kt -imports[resolved]-> ";
    EXPECT_TRUE(has_edge(g, from + "src/main/kotlin/com/acme/shapes/Circle.kt"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, from + "src/main/kotlin/com/acme/shapes.kt"))
        << test::reference_edges(g);
}

// Outside the importer's source roots (a Gradle dependency, a `tests/` tree),
// a class with one copy in the workspace is found; two copies are none.
TEST(Resolve, JvmClassOutsideTheVisibleRootsNeedsOneCopy) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g, {{"lib/src/main/java/com/acme/Circle.java", "package com.acme;\n\nclass Circle {}\n"},
            {"app/src/main/java/app/Main.java",
             "package app;\n\nimport com.acme.Circle;\nimport com.acme.Twin;\n"
             "import com.acme.Gear;\n"},
            {"a/com/acme/Twin.java", "package com.acme;\n\nclass Twin {}\n"},
            {"b/com/acme/Twin.java", "package com.acme;\n\nclass Twin {}\n"},
            // Same basename, another package: not `com.acme.Gear`.
            {"x/com/other/Gear.java", "package com.other;\n\nclass Gear {}\n"}});
    const std::string from = "app/src/main/java/app/Main.java -imports[resolved]-> ";
    EXPECT_TRUE(has_edge(g, from + "lib/src/main/java/com/acme/Circle.java"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, from + "a/com/acme/Twin.java")) << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, from + "b/com/acme/Twin.java")) << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, from + "x/com/other/Gear.java")) << test::reference_edges(g);
}

// A Java class in the package is found even when a Kotlin file of that
// package is nearer; `Gear` comes from the file declaring it, and the import
// edge goes there only, not to `Gear.kt`, which declares something else.
TEST(Resolve, KotlinImportsReachJavaClassesAndTheDeclaringFile) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/com/acme/Parts.kt", "package com.acme\n\nclass Gear\n"},
                   {"src/com/acme/Gear.kt", "package com.acme\n\nclass Other\n"},
                   {"src/com/acme/helper.java", "package com.acme;\n\nclass helper {}\n"},
                   {"src/app/Main.kt", "package app\n\nimport com.acme.helper\n"
                                       "import com.acme.Gear\n\n"
                                       "fun main() {\n    helper()\n    Gear()\n}\n"}});
    const std::string from = "src/app/Main.kt -imports[resolved]-> ";
    EXPECT_TRUE(has_edge(g, from + "src/com/acme/helper.java")) << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, from + "src/com/acme/Parts.kt")) << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, from + "src/com/acme/Gear.kt")) << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "src/app/Main.kt:main -calls[resolved]-> src/com/acme/Parts.kt:Gear"))
        << test::reference_edges(g);
}

// An UPPER_CASE `const val` is a declaration of its package, not a class file:
// the importer has no other import from the package.
TEST(Resolve, KotlinImportsAConstantFromItsDeclaringFile) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/com/acme/Limits.kt", "package com.acme\n\nconst val MAX = 1\n"},
                   {"src/com/acme/MAX.kt", "package com.acme\n\nconst val MIN = 0\n"},
                   {"src/app/Main.kt", "package app\n\nimport com.acme.MAX\n"}});
    const std::string from = "src/app/Main.kt -imports[resolved]-> ";
    EXPECT_TRUE(has_edge(g, from + "src/com/acme/Limits.kt")) << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, from + "src/com/acme/MAX.kt")) << test::reference_edges(g);
}

TEST(Resolve, KotlinNamedImportsRequireTheDeclaredPackage) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/com/acme/Wrong.kt", "package other\n\nclass Gear\n"},
                   {"src/app/Main.kt", "package app\nimport com.acme.Gear\n"}});
    const std::string edge = "src/app/Main.kt -imports[resolved]-> src/com/acme/Wrong.kt";
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
    test::load(g, {{"src/com/acme/Wrong.kt", "package com.acme\n\nclass Gear\n"}});
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
}

TEST(Resolve, KotlinNestedImportSurvivesAnUnrelatedPackageCandidate) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/com/acme/Outer.kt", "package com.acme\n\nclass Outer { class Nested }\n"},
                   {"src/com/acme/Outer/Notes.kt", "package com.acme.Outer\n\nclass Notes\n"},
                   {"src/app/Main.kt",
                    "package app\nimport com.acme.Outer.Nested\n\nfun main() { Nested() }\n"}});
    EXPECT_TRUE(has_edge(g, "src/app/Main.kt -imports[resolved]-> src/com/acme/Outer.kt"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "src/app/Main.kt -imports[resolved]-> src/com/acme/Outer/Notes.kt"))
        << test::reference_edges(g);
    EXPECT_TRUE(
        has_edge(g, "src/app/Main.kt:main -calls[resolved]-> src/com/acme/Outer.kt:Outer.Nested"))
        << test::reference_edges(g);
}

// Incremental: the declaration moving into another file of the package moves
// the import edge with it.
TEST(Resolve, KotlinImportEdgeFollowsTheDeclaration) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/com/acme/A.kt", "package com.acme\n\nclass Gear\n"},
                   {"src/com/acme/B.kt", "package com.acme\n\nclass Other\n"},
                   {"src/app/Main.kt", "package app\n\nimport com.acme.Gear\n"}});
    const std::string from = "src/app/Main.kt -imports[resolved]-> ";
    test::load(g, {{"src/com/acme/A.kt", "package com.acme\n\nclass Other2\n"}});
    EXPECT_FALSE(has_edge(g, from + "src/com/acme/A.kt")) << test::reference_edges(g);
    test::load(g, {{"src/com/acme/B.kt", "package com.acme\n\nclass Gear\n"}});
    EXPECT_TRUE(has_edge(g, from + "src/com/acme/B.kt")) << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, from + "src/com/acme/A.kt")) << test::reference_edges(g);
}

// A Kotlin file is not named after its declarations: `assist.kt` declaring
// `other` does not hide `Helper.kt` declaring `assist`. A script (`.kts`) is
// Kotlin too.
TEST(Resolve, KotlinNamedImportsFindTheDeclaringFile) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g, {{"src/com/acme/assist.kt", "package com.acme\n\nfun other() {}\n"},
            {"src/com/acme/Helper.kt", "package com.acme\n\nfun assist() {}\n"},
            {"src/app/Main.kt",
             "package app\n\nimport com.acme.assist\n\nfun main() {\n    assist()\n}\n"},
            {"src/app/Build.kts", "import com.acme.assist\n\nfun build() {\n    assist()\n}\n"}});
    EXPECT_TRUE(
        has_edge(g, "src/app/Main.kt:main -calls[resolved]-> src/com/acme/Helper.kt:assist"))
        << test::reference_edges(g);
    EXPECT_TRUE(
        has_edge(g, "src/app/Build.kts:build -calls[resolved]-> src/com/acme/Helper.kt:assist"))
        << test::reference_edges(g);
}

TEST(Resolve, KotlinDeclarationWinsOverANearerDirectoryWithoutTheName) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"src/com/acme/Helper.kt", "package com.acme\nfun assist() {}"},
                {"src/app/com/acme/Notes.kt", "package com.acme\nclass Notes"},
                {"src/app/Main.kt", "package app\nimport com.acme.assist\nfun go() { assist() }"}});
    EXPECT_TRUE(has_edge(g, "src/app/Main.kt:go -calls[resolved]-> src/com/acme/Helper.kt:assist"))
        << test::reference_edges(g);
}

TEST(Resolve, KotlinFindsADeclarationOutsideThePackageDirectory) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/main/kotlin/helpers/Helper.kt", "package com.acme\nfun assist() {}"},
                   {"src/main/kotlin/app/Main.kt",
                    "package app\nimport com.acme.assist\nfun go() { assist() }"}});
    EXPECT_TRUE(has_edge(g, "src/main/kotlin/app/Main.kt:go -calls[resolved]-> "
                            "src/main/kotlin/helpers/Helper.kt:assist"))
        << test::reference_edges(g);
}

TEST(Resolve, JvmWildcardUsesTheDeclaredPackage) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/com/acme/Wrong.kt", "package other\nclass Wrong"},
                   {"src/com/acme/Right.kt", "package com.acme\nclass Right"},
                   {"src/app/Main.kt", "package app\nimport com.acme.*\nfun go() { Right() }"}});
    EXPECT_TRUE(has_edge(g, "src/app/Main.kt -imports[resolved]-> src/com/acme/Right.kt"));
    const std::string moved = "src/app/Main.kt -imports[resolved]-> src/com/acme/Wrong.kt";
    EXPECT_FALSE(has_edge(g, moved)) << test::reference_edges(g);
    test::load(g, {{"src/com/acme/Wrong.kt", "package com.acme\nclass Wrong"}});
    EXPECT_TRUE(has_edge(g, moved)) << test::reference_edges(g);
    test::load(g, {{"src/com/acme/Wrong.kt", "package other\nclass Wrong"}});
    EXPECT_FALSE(has_edge(g, moved)) << test::reference_edges(g);
}

TEST(Resolve, KotlinWildcardImportsOnlyJvmFiles) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/app/Alias.cs", "namespace acme; class Decoy {}"},
                   {"src/acme/Right.java", "package acme; public class Right {}"},
                   {"src/app/Main.kt", "package app\nimport acme.*\nfun go() { Right() }"}});
    EXPECT_FALSE(has_edge(g, "src/app/Main.kt -imports[resolved]-> src/app/Alias.cs"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "src/app/Main.kt -imports[resolved]-> src/acme/Right.java"))
        << test::reference_edges(g);
}

TEST(Resolve, JavaStaticImportsReachTheOwnerMembers) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g,
        {{"lib/src/main/java/com/acme/Tools.java", "package com.acme; public class Tools { public "
                                                   "static void run() {} public void nope() {} }"},
         {"app/src/main/java/app/Wild.java", "package app; import static com.acme.Tools.*; "
                                             "class Wild { void go() { run(); nope(); } }"},
         {"app/src/main/java/app/Named.java", "package app; import static com.acme.Tools.run; "
                                              "class Named { void go() { run(); } }"}});
    const std::string target = "lib/src/main/java/com/acme/Tools.java:Tools.run";
    for (const auto name : {"Wild", "Named"}) {
        EXPECT_TRUE(has_edge(g, "app/src/main/java/app/" + std::string(name) + ".java:" + name +
                                    ".go -calls[resolved]-> " + target))
            << test::reference_edges(g);
    }
    EXPECT_FALSE(has_edge(g, "app/src/main/java/app/Wild.java:Wild.go -calls[resolved]-> "
                             "lib/src/main/java/com/acme/Tools.java:Tools.nope"));
}

TEST(Resolve, PhpPsr4MatchesAClassInsideABracketedNamespace) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"composer.json", R"({"autoload":{"psr-4":{"App\\":"src/"}}})"},
                   {"src/User.php", "<?php namespace App { class User {} }"},
                   {"index.php", "<?php use App\\User; new User();"}});
    EXPECT_TRUE(has_edge(g, "index.php -instantiates[resolved]-> src/User.php:App\\User"))
        << test::reference_edges(g);
}

TEST(Resolve, PhpPsr4RequiresTheSemicolonNamespaceToMatch) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"composer.json", R"({"autoload":{"psr-4":{"App\\":"src/"}}})"},
                   {"src/User.php", "<?php namespace Other; class User {}"},
                   {"index.php", "<?php use App\\User; new User();"}});
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> src/User.php"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("index.php -instantiates")) << edge;
    }
    test::load(g, {{"src/User.php", "<?php namespace Other; class User {} "
                                    "namespace App; class User {}"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/User.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -instantiates[resolved]-> src/User.php:App\\User"))
        << test::reference_edges(g);
}

} // namespace
