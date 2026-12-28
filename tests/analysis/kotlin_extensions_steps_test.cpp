// What a call of a Kotlin extension costs to resolve, in steps (steps.hpp).
#include "project.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;

// Whether a call sees an extension is asked of the file's import indexes: what one more call adds
// does not grow with the imports the file holds. The extension is of another package, seen through
// its star import, among hundreds.
TEST(KotlinExtensionSteps, SeeingAnExtensionDoesNotScanEveryImport) {
    const auto cost = [](int imports, int calls) {
        std::string app = "package app\nimport shop.Store\nimport ext.*\n";
        for (int i = 0; i < imports; ++i) {
            const auto n = std::to_string(i);
            app += "import lib" + n + ".f" + n + "\nimport star" + n + ".*\n";
        }
        app += "fun f(s: Store) {\n";
        for (int i = 0; i < calls; ++i) {
            app += "  s.shout()\n";
        }
        app += "}\n";
        const std::map<std::string, std::string> files{
            {"shop/Store.kt", "package shop\nclass Store\n"},
            {"ext/Ext.kt", "package ext\nimport shop.Store\nfun Store.shout() {}\n"},
            {"app/App.kt", app}};
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        const auto taken = ulsp::test::steps_of([&] { test::load(g, files); });
        // The path measured runs only for a certain call: through the star import, it is one.
        const auto edges = g.dump_edges();
        EXPECT_EQ(std::ranges::any_of(edges,
                                      [](const std::string& line) {
                                          return line.starts_with(
                                              "app/App.kt:f -calls[resolved]-> ext/");
                                      }),
                  calls > 0);
        return taken;
    };
    // Past the first calls, which pay for what the file's calls share.
    const auto added = [&](int imports) { return cost(imports, 200) - cost(imports, 100); };
    const std::uint64_t alone = added(0);
    const std::uint64_t among_many = added(500);
    EXPECT_GT(alone, 0U);
    EXPECT_LE(2 * among_many, 3 * alone)
        << "100 more calls: " << alone << " steps with no other import, " << among_many
        << " among 1000";
}

// Where the type of an extension is from is told by the imports of its file: they are read once,
// not for each extension that the file has.
TEST(KotlinExtensionSteps, OfAFileOfManyImportsAndManyExtensions) {
    const auto cost = [](int n) {
        std::string lib = "package shop\n";
        for (int i = 0; i < n; ++i) {
            const auto number = std::to_string(i);
            lib.append("import lib").append(number).append(".T").append(number);
            lib.append("\nimport star").append(number).append(".*\n");
        }
        for (int i = 0; i < n; ++i) {
            const auto number = std::to_string(i);
            lib.append("fun T").append(number).append(".to").append(number).append("() {}\n");
        }
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        return ulsp::test::steps_of([&] { test::load(g, {{"lib/Lib.kt", lib}}); });
    };
    EXPECT_LE(ulsp::test::growth(cost, 60), ulsp::test::linear);
}

// What a bare call in a lambda is called on is asked of the lambdas around it alone: what one more
// call adds does not grow with the lambdas of the file.
TEST(KotlinReceiverSteps, ABareCallDoesNotScanEveryLambda) {
    const auto cost = [](int lambdas, int calls) {
        std::string app = "package app\nclass Box { fun put() {} }\n"
                          "fun box(block: Box.() -> Unit) {}\n"
                          "fun g() {\n";
        for (int i = 0; i < lambdas; ++i) {
            app += "  box { }\n";
        }
        app += "}\nfun f() = box {\n";
        for (int i = 0; i < calls; ++i) {
            app += "  put()\n";
        }
        app += "}\n";
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        const auto taken = ulsp::test::steps_of([&] { test::load(g, {{"app/App.kt", app}}); });
        const auto edges = g.dump_edges();
        EXPECT_EQ(std::ranges::count(edges, "app/App.kt:f -calls[resolved]-> app/App.kt:Box.put"),
                  calls > 0 ? 1 : 0);
        return taken;
    };
    const auto added = [&](int lambdas) { return cost(lambdas, 200) - cost(lambdas, 100); };
    const std::uint64_t alone = added(0);
    const std::uint64_t among_many = added(1000);
    EXPECT_GT(alone, 0U);
    EXPECT_LE(2 * among_many, 3 * alone)
        << "100 more calls: " << alone << " steps with no other lambda, " << among_many
        << " among 1000";
}

} // namespace
