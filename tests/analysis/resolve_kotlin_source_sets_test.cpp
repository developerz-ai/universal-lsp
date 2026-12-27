// What one Kotlin file sees of another: nothing that is private to it, nothing of a source set
// that is never compiled with its own, and by an import what any module declares. The `actual`
// of an `expect` answers for it.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using Files = std::map<std::string, std::string>;

/// The edges out of `from` but for the types it names, as lines without `from`.
std::string uses(const Files& files, const std::string& from) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.starts_with(from + " -") && line.find(" -references[") == std::string::npos &&
            line.find(" -contains[") == std::string::npos) {
            out += line.substr(from.size() + 1) + "\n";
        }
    }
    return out;
}

bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

// ---- private ----------------------------------------------------------------

TEST(KotlinFilePrivate, NoOtherFileUsesIt) {
    const Files files{{"util/Nonce.kt", "package shop.util\n"
                                        "private var logger = \"util\"\n"
                                        "private infix fun Byte.and(other: Int): Int = toInt()\n"
                                        "private fun trim(s: String) = s + logger\n"
                                        "private object Hidden { fun run() {} }\n"},
                      {"app/Use.kt", "package shop.app\n"
                                     "import shop.util.*\n"
                                     "import shop.util.trim\n"
                                     "fun setup() = install { logger = \"app\" }\n"
                                     "fun low(n: Int) = n and 0xFF\n"
                                     "fun cut(s: String) = trim(s)\n"
                                     "fun read() = logger\n"
                                     "fun go() = Hidden.run()\n"}};
    for (const auto* from : {"setup", "low", "cut", "read", "go"}) {
        EXPECT_FALSE(has(uses(files, std::string("app/Use.kt:") + from), "util/Nonce.kt"))
            << from << "\n"
            << uses(files, std::string("app/Use.kt:") + from);
    }
    EXPECT_EQ(uses(files, "util/Nonce.kt:trim"), "-reads[resolved]-> util/Nonce.kt:logger\n");
}

TEST(KotlinFilePrivate, APublicOneOfTheNameIsMeant) {
    const Files files{{"a/A.kt", "package a\nprivate fun load() {}\n"},
                      {"b/B.kt", "package b\nfun load() {}\n"},
                      {"app/Use.kt", "package app\nimport a.*\nimport b.*\nfun f() { load() }\n"}};
    EXPECT_EQ(uses(files, "app/Use.kt:f"), "-calls[resolved]-> b/B.kt:load\n");
}

// ---- source sets ------------------------------------------------------------

/// `path` for a source set, as ktor names them and as Gradle does.
std::string in_ktor(const std::string& set, const std::string& file) {
    return "net/" + set + "/src/" + file;
}

std::string in_gradle(const std::string& set, const std::string& file) {
    return "net/src/" + set + "Main/kotlin/" + file;
}

TEST(KotlinSourceSets, SiblingsDoNotSeeEachOther) {
    for (const auto path : {in_ktor, in_gradle}) {
        const Files files{
            {path("common", "Pages.kt"), "package shop.net\nclass Pages\nfun help() {}\n"},
            {path("posix", "Options.kt"),
             "package shop.net\nfun assign(d: Int, size: Int) {}\nfun only() {}\n"},
            {path("jvm", "Options.kt"), "package shop.net\nfun assign(size: Int) {}\n"
                                        "fun Pages.close() {}\n"},
            {path("jvm", "Bind.kt"), "package shop.net\nfun bind() { assign(1); help() }\n"
                                     "fun alone() { only() }\n"},
            {path("common", "Use.kt"), "package shop.net\nfun use(p: Pages) { p.close() }\n"}};
        const auto bind = path("jvm", "Bind.kt");
        EXPECT_EQ(uses(files, bind + ":bind"), "-calls[resolved]-> " + path("common", "Pages.kt") +
                                                   ":help\n" + "-calls[resolved]-> " +
                                                   path("jvm", "Options.kt") + ":assign\n");
        EXPECT_EQ(uses(files, bind + ":alone"), "") << bind;
        EXPECT_EQ(uses(files, path("common", "Use.kt") + ":use"), "") << bind;
    }
}

TEST(KotlinSourceSets, ASharedSetIsSeenByEachOfItsPlatforms) {
    const auto call = [](const std::string& from, const std::string& to) {
        const Files files{{in_ktor(from, "A.kt"), "package shop\nfun a() { b() }\n"},
                          {in_ktor(to, "B.kt"), "package shop\nfun b() {}\n"},
                          {in_ktor("common", "C.kt"), "package shop\n"}};
        return has(uses(files, in_ktor(from, "A.kt") + ":a"), "-calls[resolved]->");
    };
    EXPECT_TRUE(call("jvm", "jvmAndPosix"));
    EXPECT_TRUE(call("linux", "jvmAndPosix"));
    EXPECT_TRUE(call("macosArm64", "darwin"));
    EXPECT_TRUE(call("linuxX64", "nix"));
    EXPECT_TRUE(call("js", "web"));
    EXPECT_TRUE(call("js", "nonJvm"));
    EXPECT_TRUE(call("jvm", "common"));
    EXPECT_FALSE(call("jvm", "nonJvm"));
    EXPECT_FALSE(call("jvm", "nix"));
    EXPECT_FALSE(call("nix", "jvm"));
    EXPECT_FALSE(call("jvm", "wasmJs"));
    EXPECT_FALSE(call("common", "jvm"));
    EXPECT_FALSE(call("jvmAndPosix", "posix"));
    EXPECT_TRUE(call("desktop", "jvm")) << "a name nobody knows says nothing";
    // `Android` begins as the word between two names does.
    EXPECT_TRUE(call("android", "jvmAndAndroid"));
    EXPECT_TRUE(call("android", "androidAndJvm"));
    EXPECT_TRUE(call("jvm", "nonAndroid"));
    EXPECT_FALSE(call("js", "jvmAndAndroid"));
    EXPECT_FALSE(call("android", "nonAndroid"));
    EXPECT_FALSE(call("linux", "nonAndroidNativeAndLinux"));
}

// A set between `common` and the platforms has the name its build file gives it.
TEST(KotlinSourceSets, ASetOfAnyNameIsSeenByThoseItIsMadeFor) {
    const auto call = [](const std::string& from, const std::string& to) {
        const auto path = [](const std::string& set, const std::string& file) {
            return "net/src/" + set + "/kotlin/" + file;
        };
        const Files files{{path(from, "A.kt"), "package shop\nfun a() { b() }\n"},
                          {path(to, "B.kt"), "package shop\nfun b() {}\n"}};
        return has(uses(files, path(from, "A.kt") + ":a"), "-calls[resolved]->");
    };
    EXPECT_TRUE(call("jvmMain", "commonJvmAndroid"));
    EXPECT_TRUE(call("jvmTest", "commonJvmAndroid"));
    EXPECT_TRUE(call("androidMain", "commonJvmAndroid"));
    EXPECT_TRUE(call("androidHostTest", "commonJvmAndroid"));
    EXPECT_TRUE(call("commonJvmAndroid", "commonMain"));
    EXPECT_TRUE(call("jvmMain", "jvmAndAndroidMain"));
    EXPECT_TRUE(call("iosArm64Main", "nativeMain"));
    EXPECT_TRUE(call("jvmTest", "jvmCommonTest"));
    EXPECT_FALSE(call("commonJvmAndroid", "jvmMain"));
    EXPECT_FALSE(call("commonMain", "commonJvmAndroid"));
    EXPECT_FALSE(call("jsMain", "commonJvmAndroid"));
    EXPECT_FALSE(call("jvmMain", "jvmTest")) << "no program is compiled with its tests";
    // The module may have no platforms but these, where the tests name none that is not one.
    EXPECT_TRUE(call("commonTest", "commonJvmAndroid"));
    EXPECT_FALSE(call("jsTest", "commonJvmAndroid"));
    EXPECT_FALSE(call("jvmAndJsTest", "commonJvmAndroid"));
    EXPECT_FALSE(call("nonJvmTest", "commonJvmAndroid"));
    EXPECT_FALSE(call("commonTest", "jvmMain"));
    EXPECT_FALSE(call("commonTest", "commonJvmAndroidTest"));
    EXPECT_FALSE(call("jvmMain", "integration")) << "a name that says nothing";
}

TEST(KotlinSourceSets, ASetOfAnotherModuleIsNot) {
    const Files files{{"net/src/jvmMain/kotlin/A.kt", "package shop\nfun a() { b() }\n"},
                      {"app/src/commonJvmAndroid/kotlin/B.kt", "package shop\nfun b() {}\n"}};
    EXPECT_FALSE(has(uses(files, "net/src/jvmMain/kotlin/A.kt:a"), "[resolved]"));
}

// ---- expect and actual ------------------------------------------------------

TEST(KotlinExpect, AnActualAnswersForTheExpect) {
    for (const auto path : {in_ktor, in_gradle}) {
        const Files files{
            {path("common", "P.kt"), "package shop\n"
                                     "internal expect fun proxy(url: String): String?\n"
                                     "expect val limit: Int\n"
                                     "expect class Lock { fun lock() }\n"
                                     "expect fun String.cut(): String\n"
                                     "fun connect(url: String) = proxy(url)\n"},
            {path("jvm", "P.jvm.kt"), "package shop\n"
                                      "internal actual fun proxy(url: String): String? = null\n"
                                      "internal fun proxy(url: Int): String? = null\n"
                                      "actual val limit = 1\n"
                                      "actual class Lock { actual fun lock() {} }\n"
                                      "actual fun String.cut() = this\n"
                                      "fun near() = proxy(\"x\")\n"}};
        const auto common = path("common", "P.kt") + ":";
        const auto jvm = path("jvm", "P.jvm.kt") + ":";
        for (const auto* each : {"proxy", "limit", "Lock.lock", "String.cut"}) {
            EXPECT_TRUE(has(uses(files, jvm + each),
                            std::string("-overrides[resolved]-> ") + common + each + "\n"))
                << each << "\n"
                << uses(files, jvm + each);
        }
        EXPECT_EQ(uses(files, common + "connect"), "-calls[resolved]-> " + common + "proxy\n");
    }
}

TEST(KotlinExpect, WithNoExpectOfItsParametersThereIsNoEdge) {
    const Files files{{in_ktor("common", "P.kt"), "package shop\n"
                                                  "expect fun proxy(url: String): String?\n"
                                                  "fun plain() {}\n"},
                      {in_ktor("jvm", "P.kt"), "package shop\n"
                                               "actual fun proxy(url: Int): String? = null\n"
                                               "actual fun plain() {}\n"}};
    EXPECT_EQ(uses(files, in_ktor("jvm", "P.kt") + ":proxy"), "");
    EXPECT_EQ(uses(files, in_ktor("jvm", "P.kt") + ":plain"), "");
}

// ---- another module ---------------------------------------------------------

TEST(KotlinImports, AClassOfAnotherModuleIsFound) {
    for (const auto* core :
         {"core/src/main/java/shop/Runner.java", "core/src/main/kotlin/shop/Runner.kt"}) {
        const bool java = std::string(core).ends_with(".java");
        const Files files{
            {core, java ? "package shop;\npublic class Runner {\n  public void run() {}\n}\n"
                        : "package shop\nclass Runner {\n  fun run() {}\n}\n"},
            {"docs/src/main/kotlin/shop/docs/Use.kt",
             "package shop.docs\nimport shop.Runner\nfun use() { Runner().run() }\n"}};
        const auto found = uses(files, "docs/src/main/kotlin/shop/docs/Use.kt:use");
        EXPECT_TRUE(has(found, std::string("-calls[resolved]-> ") + core + ":Runner.run\n"))
            << found;
    }
}

// What is `internal` in one module no other sees: there the library's own of the name is meant.
TEST(KotlinImports, AnInternalNameOfAnotherModuleIsNotMeant) {
    const std::string body =
        "import shop.*\nfun bare() { start() }\nfun on(s: String) { s.hex() }\n";
    for (const std::string shown : {"", "internal "}) {
        for (const bool gradle : {true, false}) {
            const auto path = [&](const std::string& module, const std::string& set) {
                return gradle ? module + "/src/" + set + "Main/kotlin/A.kt"
                              : module + "/" + set + "/src/A.kt";
            };
            const Files files{{path("core", "common"), "package shop\n" + shown +
                                                           "fun start() {}\n" + shown +
                                                           "fun String.hex(): String = this\n"},
                              {path("core", "jvm"), "package app\n" + body},
                              {path("net", "jvm"), "package app\n" + body}};
            const std::string to = "-calls[resolved]-> " + path("core", "common");
            for (const std::string from : {":bare", ":on"}) {
                const std::string name = from == ":on" ? ":String.hex\n" : ":start\n";
                EXPECT_TRUE(has(uses(files, path("core", "jvm") + from), to + name))
                    << shown << from << gradle;
                EXPECT_EQ(has(uses(files, path("net", "jvm") + from), to + name), shown.empty())
                    << shown << from << gradle;
            }
        }
    }
}

// Two modules that both declare it: neither is certain.
TEST(KotlinImports, OfTwoModulesNeitherIsMeantForCertain) {
    const std::string runner = "package shop\nclass Runner {\n  fun run() {}\n}\n";
    const Files files{{"a/src/main/kotlin/shop/Runner.kt", runner},
                      {"b/src/main/kotlin/shop/Runner.kt", runner},
                      {"docs/src/main/kotlin/shop/docs/Use.kt",
                       "package shop.docs\nimport shop.Runner\nfun use() { Runner().run() }\n"}};
    const auto found = uses(files, "docs/src/main/kotlin/shop/docs/Use.kt:use");
    EXPECT_FALSE(has(found, "-calls[")) << found;
}

// `import shop.*` shows all of a package, the part of it in another module too.
TEST(KotlinImports, AStarShowsAPackageOfTwoModules) {
    Files files{{"host/common/src/T.kt", "package shop\nfun start() {}\n"},
                {"app/jvm/test/E.kt", "package shop\nclass Engine\n"},
                {"app/jvm/test/Use.kt", "package app\nimport shop.*\nfun use() = start()\n"}};
    EXPECT_EQ(uses(files, "app/jvm/test/Use.kt:use"),
              "-calls[resolved]-> host/common/src/T.kt:start\n");
    files["other/common/src/T.kt"] = "package shop\nfun start() {}\n";
    EXPECT_FALSE(has(uses(files, "app/jvm/test/Use.kt:use"), "[resolved]"));
    files.erase("other/common/src/T.kt");
    files["app/jvm/test/E.kt"] = "package shop\nfun start() {}\n";
    EXPECT_EQ(uses(files, "app/jvm/test/Use.kt:use"),
              "-calls[resolved]-> app/jvm/test/E.kt:start\n")
        << "the nearest one, where two have it";
    files["app/jvm/test/E.kt"] = "package shop\nclass Engine\n";
    files["app/jvm/test/Use.kt"] = "package app\nimport shop.start\nfun use() = start()\n";
    EXPECT_EQ(uses(files, "app/jvm/test/Use.kt:use"),
              "-calls[resolved]-> host/common/src/T.kt:start\n");
}

} // namespace
