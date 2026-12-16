// JVM import resolution: Kotlin top-level and wildcard imports across source
// roots, Java static imports, and the project/source-set boundaries that keep
// a sibling tree's same-named declarations out of the answer.
#include "analysis/parse/language_registry.hpp"
#include "engine/plugin/compile_rules.hpp"
#include "project.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

// `import com.acme.assist` names a top-level function in some file of the
// package, not a file named after it; `a.b.*` keeps its star.
TEST(Resolve, KotlinImportsTopLevelDeclarationsAndWildcards) {
    CodeGraph g;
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
    CodeGraph g;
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
        CodeGraph g;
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
    CodeGraph g;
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
    CodeGraph g;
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
    CodeGraph g;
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
    CodeGraph g;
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
    CodeGraph g;
    test::load(g, {{"src/com/acme/Limits.kt", "package com.acme\n\nconst val MAX = 1\n"},
                   {"src/com/acme/MAX.kt", "package com.acme\n\nconst val MIN = 0\n"},
                   {"src/app/Main.kt", "package app\n\nimport com.acme.MAX\n"}});
    const std::string from = "src/app/Main.kt -imports[resolved]-> ";
    EXPECT_TRUE(has_edge(g, from + "src/com/acme/Limits.kt")) << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, from + "src/com/acme/MAX.kt")) << test::reference_edges(g);
}

TEST(Resolve, KotlinNamedImportsRequireTheDeclaredPackage) {
    CodeGraph g;
    test::load(g, {{"src/com/acme/Wrong.kt", "package other\n\nclass Gear\n"},
                   {"src/app/Main.kt", "package app\nimport com.acme.Gear\n"}});
    const std::string edge = "src/app/Main.kt -imports[resolved]-> src/com/acme/Wrong.kt";
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
    test::load(g, {{"src/com/acme/Wrong.kt", "package com.acme\n\nclass Gear\n"}});
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
}

TEST(Resolve, KotlinNestedImportSurvivesAnUnrelatedPackageCandidate) {
    CodeGraph g;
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
    CodeGraph g;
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
    CodeGraph g;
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
    CodeGraph g;
    test::load(g,
               {{"src/com/acme/Helper.kt", "package com.acme\nfun assist() {}"},
                {"src/app/com/acme/Notes.kt", "package com.acme\nclass Notes"},
                {"src/app/Main.kt", "package app\nimport com.acme.assist\nfun go() { assist() }"}});
    EXPECT_TRUE(has_edge(g, "src/app/Main.kt:go -calls[resolved]-> src/com/acme/Helper.kt:assist"))
        << test::reference_edges(g);
}

TEST(Resolve, KotlinFindsADeclarationOutsideThePackageDirectory) {
    CodeGraph g;
    test::load(g, {{"src/main/kotlin/helpers/Helper.kt", "package com.acme\nfun assist() {}"},
                   {"src/main/kotlin/app/Main.kt",
                    "package app\nimport com.acme.assist\nfun go() { assist() }"}});
    EXPECT_TRUE(has_edge(g, "src/main/kotlin/app/Main.kt:go -calls[resolved]-> "
                            "src/main/kotlin/helpers/Helper.kt:assist"))
        << test::reference_edges(g);
}

TEST(Resolve, JvmWildcardUsesTheDeclaredPackage) {
    CodeGraph g;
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
    CodeGraph g;
    test::load(g, {{"src/app/Alias.cs", "namespace acme; class Decoy {}"},
                   {"src/acme/Right.java", "package acme; public class Right {}"},
                   {"src/app/Main.kt", "package app\nimport acme.*\nfun go() { Right() }"}});
    EXPECT_FALSE(has_edge(g, "src/app/Main.kt -imports[resolved]-> src/app/Alias.cs"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "src/app/Main.kt -imports[resolved]-> src/acme/Right.java"))
        << test::reference_edges(g);
}

TEST(Resolve, JavaStaticImportsReachTheOwnerMembers) {
    CodeGraph g;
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

} // namespace
