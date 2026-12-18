#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace {
using namespace ulsp::analysis;

TEST(ResolveIncludes, EnvironmentCanDemoteAnOrdinaryDuplicateRoot) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"first/api.hpp", "struct First {};\n"},
         {"second/api.hpp", "struct Second {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["g++","-Ifirst","-Isecond","main.cpp"]}])"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "main.cpp -imports[resolved]-> first/api.hpp"), edges.end());
}

TEST(ResolveIncludes, EnvironmentMayShadowIndexedSystemRoot) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"system/api.hpp", "struct System {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["g++","-isystem","system","main.cpp"]}])"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "main.cpp -imports[resolved]-> system/api.hpp"),
              edges.end());
}

TEST(ResolveIncludes, PrefixOptionCanPrecedeSystemRoot) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"after/api.hpp", "struct After {};\n"},
         {"system/api.hpp", "struct System {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["g++","-iprefix","/ws/","-iwithprefixbefore","after","-isystem","system","main.cpp"]}])"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "main.cpp -imports[resolved]-> system/api.hpp"),
              edges.end());
}

TEST(ResolveIncludes, SysrootPrefixedIncludeIsNotWorkspaceRelative) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"=include/api.hpp", "struct Local {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["g++","--sysroot=/opt/sdk","-I=include","main.cpp"]}])"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "main.cpp -imports[resolved]-> =include/api.hpp"),
              edges.end());
}

TEST(ResolveIncludes, MixedLegacySeparatorEntriesDoNotAgreeOnQuotedHeader) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"shared.hpp", "#include \"api.hpp\"\n"},
         {"api.hpp", "struct Local {};\n"},
         {"alt/api.hpp", "struct Alternate {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"one.cpp","arguments":["g++","-iquote","alt","one.cpp"]},{"directory":"/ws","file":"two.cpp","arguments":["g++","-I-","-iquote","alt","two.cpp"]}])"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "shared.hpp -imports[resolved]-> alt/api.hpp"), edges.end());
    EXPECT_EQ(std::ranges::find(edges, "shared.hpp -imports[resolved]-> api.hpp"), edges.end());
}

TEST(ResolveIncludes, LegacySeparatorDisablesQuotedIncluderDirectory) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g, {{"main.cpp", "#include \"api.hpp\"\n"},
            {"api.hpp", "struct Local {};\n"},
            {"compile_commands.json",
             R"([{"directory":"/ws","file":"main.cpp","arguments":["g++","-I-","main.cpp"]}])"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "main.cpp -imports[resolved]-> api.hpp"), edges.end());
}

TEST(ResolveIncludes, LegacyIncludeSeparatorChangesEarlierRootToQuoteOnly) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"before/api.hpp", "struct Before {};\n"},
         {"after/api.hpp", "struct After {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["g++","-Ibefore","-I-","-Iafter","main.cpp"]}])"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "main.cpp -imports[resolved]-> before/api.hpp"),
              edges.end());
}

TEST(ResolveIncludes, FrameworkOptionOperandIsNotAnotherOption) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"include/api.hpp", "struct Local {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["clang++","-iframework","-Iinclude","main.cpp"]}])"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "main.cpp -imports[resolved]-> include/api.hpp"),
              edges.end());
}

TEST(ResolveIncludes, FrameworkSearchRootCanShadowOrdinaryInclude) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <Vendor/api.hpp>\n"},
         {"include/Vendor/api.hpp", "struct Local {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["clang++","-F","/opt/frameworks","-Iinclude","main.cpp"]}])"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "main.cpp -imports[resolved]-> include/Vendor/api.hpp"),
              edges.end());
}
} // namespace
