// C#'s `[Audit]`, which names the class `AuditAttribute` (plugin.lua `attribute_suffix`,
// resolve/attribute_names.cpp): no reference spells that name.
#include "one_save.hpp"
#include "project.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

const std::string kAudit = "using System;\nnamespace Shop;\n"
                           "public class AuditAttribute : Attribute { }\n";

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

TEST(CSharpAttributes, AreNamedWithoutTheirSuffix) {
    const auto found = edges({{"Audit.cs", kAudit},
                              {"Use.cs", "using Shop;\nnamespace Web;\n[Audit]\nclass A {\n"
                                         "  [Audit] void F() { }\n"
                                         "  [AuditAttribute] void G() { }\n}\n"}});
    for (const std::string user : {"Web.A", "Web.A.F", "Web.A.G"}) {
        expect(found, "Use.cs:" + user + " -decorates[resolved]-> Audit.cs:Shop.AuditAttribute");
    }
}

// The class `Audit` is no attribute, and an alias of one is.
TEST(CSharpAttributes, AreMeantBeforeATypeOfTheShortName) {
    expect(edges({{"Audit.cs", kAudit},
                  {"Row.cs", "namespace Web;\nclass Audit { }\n"},
                  {"Use.cs", "using Shop;\nnamespace Web;\n[Audit]\nclass A { }\n"}}),
           "Use.cs:Web.A -decorates[resolved]-> Audit.cs:Shop.AuditAttribute");
    expect(edges({{"Audit.cs", kAudit},
                  {"Use.cs", "using Audit = Shop.AuditAttribute;\n[Audit]\nclass A { }\n"}}),
           "Use.cs:A -decorates[resolved]-> Audit.cs:Shop.AuditAttribute");
}

// Which one is meant is not known where the file does not see its namespace.
TEST(CSharpAttributes, AreNotProvenWhereTheirNamespaceIsNotInSight) {
    const auto found =
        edges({{"Audit.cs", kAudit}, {"Use.cs", "namespace Web;\n[Audit]\nclass A { }\n"}});
    EXPECT_EQ(found.find("-decorates["), std::string::npos) << found;
}

class CSharpAttributeSaves : public ::testing::TestWithParam<test::Save> {};

TEST_P(CSharpAttributeSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(CSharpAttributeSaves, LeaveWhatAFreshGraphSaysWhenRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

INSTANTIATE_TEST_SUITE_P(
    Each, CSharpAttributeSaves,
    ::testing::Values(
        test::Save{"Declared",
                   {{"Audit.cs", "using System;\nnamespace Shop;\nclass Other { }\n"},
                    {"Use.cs", "using Shop;\nnamespace Web;\n[Audit]\nclass A { }\n"}},
                   {{"Audit.cs", kAudit}}},
        test::Save{"Renamed",
                   {{"Audit.cs", kAudit},
                    {"Use.cs", "using Shop;\nnamespace Web;\n[Audit]\nclass A { }\n"}},
                   {{"Audit.cs", "namespace Shop;\npublic class TraceAttribute { }\n"}}}),
    [](const auto& made) { return made.param.name; });

} // namespace
