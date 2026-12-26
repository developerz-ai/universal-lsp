// What one Kotlin file sees of another.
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

} // namespace
