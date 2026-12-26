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

} // namespace
