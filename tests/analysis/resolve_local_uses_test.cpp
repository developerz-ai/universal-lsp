// A local variable hides a function of its name from calls (`@reference.local`).
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

/// What the body of `use` calls or constructs, in a file that defines `run` and `K`.
std::vector<std::string> called(const std::string& path, const std::string& text) {
    graph::CodeGraph g;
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

INSTANTIATE_TEST_SUITE_P(Scripts, LocalUses, testing::Values("js", "ts", "tsx"),
                         [](const auto& param) { return param.param; });

TEST(LocalUsesJsx, AComponentParameterHidesAComponent) {
    const std::string page = "function K() { return <p/> }\n";
    EXPECT_EQ(called("a.tsx", page + "function use() { return <K/> }\n"), Names{"K"});
    EXPECT_EQ(called("a.tsx", page + "function use(K) { return <K/> }\n"), Names{});
}

TEST(LocalUsesModule, AFilesOwnNamesHideNothing) {
    EXPECT_EQ(called("a.js", "const run = () => 1\nfunction use() { run() }\n"), Names{"run"});
    graph::CodeGraph g;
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

TEST(LocalUsesVocabulary, NeedsALocalsQuery) {
    const auto& ts = test::language("typescript");
    parse::LanguageSpec spec;
    spec.grammar = find_grammar("typescript");
    spec.rules = ts.rules();
    spec.rules.locals_query.clear();
    spec.rules.facts_query = "(call_expression function: (identifier) @reference.local)";
    const parse::Language bare(spec);
    EXPECT_THROW((void)bare.queries(), ulsp::core::ConfigError);
}

} // namespace
