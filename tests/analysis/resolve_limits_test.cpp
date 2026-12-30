// One file's references may take only so much time to look up (Resolver::resolve): the
// files after it wait. The time is counted, a microsecond for each look at it, so that a file with
// little to look up is within it on any machine: the limit is 20,000 looks, the files to cut short
// take over 100,000, and one with 3,000 definitions and nothing to look up takes one for each.
#include "analysis/resolve/resolver.hpp"
#include "held_clock.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using namespace std::chrono_literals;

class ResolveLimits : public ::testing::Test {
protected:
    resolve::FileId add(const std::string& path, std::string_view text,
                        std::string_view language = "python") {
        return resolver_.upsert(path, resolve::in_memory(std::make_shared<const extract::FileFacts>(
                                          test::extract(language, text))));
    }

    static bool calls(std::span<const resolve::ResolvedEdge> edges) {
        return std::ranges::any_of(edges,
                                   [](const auto& e) { return e.kind == graph::EdgeKind::calls; });
    }

    resolve::Resolver resolver_{parse::LanguageRegistry::builtin()};
    test::HeldClock clock_{1us};
};

TEST_F(ResolveLimits, AFileThatTakesTooLongDoesNotHoldTheOthers) {
    // Each call has every definition of the name to look at.
    const std::string script = "javascript"; // a Python module's are not gone through (PythonSteps)
    std::string text = "function g() {}\ng();\n";
    constexpr std::size_t kTimes = 6000;
    for (std::size_t i = 0; i < kTimes; ++i) {
        text += "function f() {}\nf();\n";
    }
    const auto slow = add("a.js", text, script);
    const auto next = add("b.js", "function f() {}\nf();\n", script);

    resolver_.resolve([](auto, auto) {}, 20ms);

    ASSERT_EQ(resolver_.cut_short().size(), 1U);
    EXPECT_EQ(resolver_.cut_short().front(), slow);
    EXPECT_TRUE(calls(resolver_.edges(slow))) << "what it got to stays";
    EXPECT_TRUE(calls(resolver_.edges(next)));
    EXPECT_EQ(resolver_.resolution(slow).over_cap, kTimes) << "every reference is counted";

    // Edited to something that can be looked up, it is as any other.
    add("a.js", "function g() {}\ng();\n", script);
    resolver_.resolve([](auto, auto) {});
    EXPECT_TRUE(resolver_.cut_short().empty());
    EXPECT_EQ(resolver_.resolution(slow).over_cap, 0U);
}

// Nor do its imports, each of which has every definition of the name to look at. What it says
// through imports that were not all read, nobody knows: none of its references has an edge.
TEST_F(ResolveLimits, ImportsThatTakeTooLongDoNotHoldTheOthers) {
    std::string imports = "package q\n";
    std::string functions = "package p\n";
    constexpr int kTimes = 3000;
    for (int i = 0; i < kTimes; ++i) {
        imports += "import p.f\n";
        functions += "fun f() {}\n";
    }
    const auto slow = add("a.kt", imports + "fun g() {}\nfun run() { g() }\n", "kotlin");
    (void)add("f.kt", functions, "kotlin");
    const auto next = add("z.kt", "package z\nfun g() {}\nfun run() { g() }\n", "kotlin");

    resolver_.resolve([](auto, auto) {}, 20ms);

    ASSERT_EQ(resolver_.cut_short().size(), 1U);
    EXPECT_EQ(resolver_.cut_short().front(), slow);
    EXPECT_EQ(resolver_.resolution(slow).imports.size(), std::size_t{kTimes}) << "one a row";
    EXPECT_FALSE(calls(resolver_.edges(slow)));
    EXPECT_GT(resolver_.resolution(slow).over_cap, 0U);
    EXPECT_TRUE(calls(resolver_.edges(next)));
}

// The limit holds inside one lookup too: here it is the file's only one, and its last.
TEST_F(ResolveLimits, AReferenceThatTakesTooLongDoesNotHoldTheOthers) {
    // None takes no argument: each asks all the others for a default.
    std::string text;
    constexpr int kOverloads = 3000;
    for (int i = 0; i < kOverloads; ++i) {
        text += "void f(int a);\n";
    }
    const auto slow = add("a.cpp", text + "void run() { f(); }\n", "cpp");
    const auto next = add("b.cpp", "void g();\nvoid run() { g(); }\n", "cpp");

    resolver_.resolve([](auto, auto) {}, 20ms);

    ASSERT_EQ(resolver_.cut_short().size(), 1U);
    EXPECT_EQ(resolver_.cut_short().front(), slow);
    EXPECT_EQ(resolver_.resolution(slow).over_cap, 1U);
    EXPECT_TRUE(calls(resolver_.edges(next)));
}

} // namespace
