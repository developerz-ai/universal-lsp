// A local variable hides a function of its name from calls (`@reference.local`).
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

/// What the body of `use` calls or constructs, in a file that defines `run` and `K`.
std::vector<std::string> called(const std::string& path, const std::string& text) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{path, text}});
    std::vector<std::string> out;
    for (const auto& e : g.dump_edges()) {
        const auto from = path + ":use -";
        if (e.starts_with(from + "calls") || e.starts_with(from + "instantiates")) {
            out.push_back(e.substr(e.rfind(':') + 1));
        }
    }
    return out;
}

using Names = std::vector<std::string>;

class LocalUses : public testing::TestWithParam<std::string> {};

TEST_P(LocalUses, HideAFunctionOfTheName) {
    const auto in = [](const std::string& use) {
        return called("a." + GetParam(), "function run() {}\nclass K {}\n" + use);
    };
    EXPECT_EQ(in("function use() { run(); new K() }\n"), (Names{"run", "K"}));
    EXPECT_EQ(in("function use() { const run = pick(); run() }\n"), Names{});
    EXPECT_EQ(in("function use() { const [n, run] = pick(); run() }\n"), Names{});
    EXPECT_EQ(in("function use(run) { run() }\n"), Names{});
    EXPECT_EQ(in("function use(K) { new K() }\n"), Names{});
    // Around the local's block the function is seen again.
    EXPECT_EQ(in("function use() { { const run = pick(); run() } run() }\n"), Names{"run"});
    // A local function is one the index has.
    EXPECT_EQ(in("function use() { const run = () => 1; run() }\n"), Names{"use.run"});
    EXPECT_EQ(in("function use() { let run; run = () => 1; run() }\n"), Names{"use.run"});
}

TEST_P(LocalUses, ALocalHidesFromItsOwnPlaceOnly) {
    const auto in = [](const std::string& use) {
        return called("a." + GetParam(), "function run() {}\nclass K {}\n" + use);
    };
    // The definition of another block's `run` says nothing about this one.
    EXPECT_EQ(in("function use() { const run = pick(); { const run = () => 1 } run() }\n"),
              Names{});
    EXPECT_EQ(in("function use() { const run = pick(); { function run() {} } run() }\n"), Names{});
    EXPECT_EQ(in("function use() { let run = pick(); { function run() {} run() } }\n"),
              Names{"use.run"});
    EXPECT_EQ(in("function use() { let run; on(() => { run = () => 1 }); run() }\n"),
              Names{"use.run"});
    // What is assigned further down is not what is called here, unless the call runs later.
    EXPECT_EQ(in("function use() { let run = pick(); run(); run = () => 1 }\n"), Names{});
    EXPECT_EQ(in("function use(run) { run(); run = () => 1 }\n"), Names{});
    EXPECT_EQ(in("function use() { let run; on(() => { run() }); run = () => 1 }\n"),
              Names{"use.run"});
    EXPECT_EQ(in("function use() { let run; on(() => run()); run = () => 1 }\n"), Names{"use.run"});
    EXPECT_EQ(in("function use() { switch (n) { case 0: let run = pick() } run() }\n"),
              Names{"run"});
    EXPECT_EQ(in("function use() { do var run = pick(); while (no); run() }\n"), Names{});
    // A property of the name is another thing.
    EXPECT_EQ(in("function use() { const run = pick(); out.run = () => 1; run() }\n"), Names{});
    EXPECT_EQ(in("function use() { const run = pick(); on({ run: () => 1 }); run() }\n"), Names{});
    // `var` hides in the whole function; a loop without a keyword declares nothing.
    EXPECT_EQ(in("function use() { if (ok) { var run = pick() } run() }\n"), Names{});
    EXPECT_EQ(in("function use() { if (ok) { let run = pick() } run() }\n"), Names{"run"});
    EXPECT_EQ(in("function use() { for (run of [run]) { run() } }\n"), Names{"run"});
    EXPECT_EQ(in("function use() { for (const run of all) { run() } }\n"), Names{});
}

INSTANTIATE_TEST_SUITE_P(Scripts, LocalUses, testing::Values("js", "ts", "tsx"),
                         [](const auto& param) { return param.param; });

TEST(LocalUsesJsx, AComponentParameterHidesAComponent) {
    const std::string page = "function K() { return <p/> }\n";
    EXPECT_EQ(called("a.tsx", page + "function use() { return <K/> }\n"), Names{"K"});
    EXPECT_EQ(called("a.tsx", page + "function use(K) { return <K/> }\n"), Names{});
}

TEST(LocalUsesJsx, AComponentIsAnyNameWithoutASmallFirstLetter) {
    for (const std::string path : {"a.jsx", "a.tsx"}) {
        const auto in = [&](const std::string& use) {
            return called(path, "function _Box() {}\nfunction box() {}\n" + use);
        };
        EXPECT_EQ(in("function use() { return <_Box/> }\n"), Names{"_Box"}) << path;
        EXPECT_EQ(in("function use() { return <_Box></_Box> }\n"), Names{"_Box"}) << path;
        EXPECT_EQ(in("function use() { return <box/> }\n"), Names{}) << path;
    }
}

TEST(LocalUsesModule, AFilesOwnNamesHideNothing) {
    EXPECT_EQ(called("a.js", "const run = () => 1\nfunction use() { run() }\n"), Names{"run"});
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.js", "import { run } from './b'\nfunction use() { run() }\n"},
                   {"b.js", "export function run() {}\n"}});
    EXPECT_NE(test::reference_edges(g).find("a.js:use -calls[resolved]-> b.js:run\n"),
              std::string::npos);
}

TEST(LocalUsesLua, ALocalIsSeenPastItsDeclaration) {
    const std::string run = "function run() end\n";
    EXPECT_EQ(called("a.lua", run + "function use() run() end\n"), Names{"run"});
    EXPECT_EQ(called("a.lua", run + "function use() local run = pick(); run() end\n"), Names{});
    EXPECT_EQ(called("a.lua", run + "function use(run) run() end\n"), Names{});
    EXPECT_EQ(called("a.lua", run + "function use() local run = run() end\n"), Names{"run"});
}

TEST(LocalUsesLua, TheLastDeclarationDecides) {
    const std::string run = "function run() end\n";
    EXPECT_EQ(called("a.lua", run + "function use() local run = function() end; run() end\n"),
              Names{"use.run"});
    EXPECT_EQ(called("a.lua", run + "function use() local run = pick(); "
                                    "local run = function() end; run() end\n"),
              Names{"use.run"});
    EXPECT_EQ(called("a.lua", run + "function use() local run = pick(); "
                                    "local function run() end run() end\n"),
              Names{"use.run"});
    EXPECT_EQ(called("a.lua", run + "function use() local run = function() end; "
                                    "local run = pick(); run() end\n"),
              Names{});
}

TEST(LocalUsesLua, ManyDeclarationsOfOneNameTakeNoTimeEach) {
    // Each call has one meaning; recording every declaration before it for
    // every call was a hundred million records here.
    std::string text = "function run() end\nfunction use()\n";
    for (int i = 0; i < 10000; ++i) {
        text += "local run = pick()\n";
    }
    for (int i = 0; i < 10000; ++i) {
        text += "run()\n";
    }
    EXPECT_EQ(called("a.lua", text + "end\n"), Names{});
}

TEST(LocalUsesVocabulary, NeedsALocalsQuery) {
    const auto& ts = test::language("typescript");
    parse::LanguageSpec spec;
    spec.grammar = find_grammar("typescript");
    spec.rules = ts.rules();
    spec.rules.locals_query = {};
    spec.rules.facts_query = "(call_expression function: (identifier) @reference.local)";
    const parse::Language bare(spec);
    EXPECT_THROW((void)bare.queries(), ulsp::core::ConfigError);
}

} // namespace
