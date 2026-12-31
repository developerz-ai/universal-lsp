// A rename and a deletion of a C# attribute, which code names without its suffix: `[Audit]` is an
// `AuditAttribute`. Each left those places as they were, and nobody told of them.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace ulsp::test {
namespace {

const std::string kAudit = "using System;\nnamespace Shop;\n"
                           "public class AuditAttribute : Attribute {\n"
                           "  public AuditAttribute(string why = \"\") { }\n}\n";

class EngineMcpShortAttribute : public McpFixture {
protected:
    std::string renamed(const std::string& now, const std::string& more = "") {
        return call("rename", R"({"handle":"Shop.AuditAttribute","new_name":")" + now +
                                  R"(","apply":true)" + more + "}")
            .text;
    }
};

TEST_F(EngineMcpShortAttribute, IsRenamedAsItIsWritten) {
    const auto use = [](const std::string& brief, const std::string& whole) {
        return "using Shop;\nnamespace Web;\n[" + brief + "]\nclass A {\n  [" + brief +
               "(\"x\")] void F([" + brief + "] int x) { }\n  [return: " + brief +
               "] int G() { return 1; }\n  [" + whole +
               "] void H() { }\n  object I() { return typeof(" + whole + "); }\n}\n";
    };
    const std::string row = "namespace Rows;\nclass Audit { }\nclass Row { Audit Audit; }\n";
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Use.cs", use("Audit", "AuditAttribute"));
    spit(repo() / "Row.cs", row);
    start();
    const auto done = renamed("TraceAttribute");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "Use.cs"), use("Trace", "TraceAttribute")) << done;
    EXPECT_NE(slurp(repo() / "Audit.cs").find("public TraceAttribute("), std::string::npos);
    EXPECT_EQ(slurp(repo() / "Row.cs"), row) << "a class of that name is no attribute";
}

// What has no such suffix is named whole.
TEST_F(EngineMcpShortAttribute, IsNamedWholeWhereTheNewNameHasNoSuffix) {
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Use.cs", "using Shop;\n[Audit]\nclass A { }\n");
    start();
    const auto done = renamed("Trace");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "Use.cs"), "using Shop;\n[Trace]\nclass A { }\n") << done;
}

// Which of a `Trace` and a `TraceAttribute` `[Trace]` is no compiler says: it is an error.
TEST_F(EngineMcpShortAttribute, IsNamedWholeWhereItsNewShortNameIsTaken) {
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Trace.cs", "namespace Shop;\npublic class Trace : System.Attribute { }\n");
    spit(repo() / "Use.cs", "using Shop;\n[Audit]\nclass A { }\n");
    start();
    const auto done = renamed("TraceAttribute");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "Use.cs"), "using Shop;\n[TraceAttribute]\nclass A { }\n") << done;
}

// `[Trace]` would be either of the two, whether it is written there now or stood there.
TEST_F(EngineMcpShortAttribute, IsAskedAboutWhereTheOtherOfTheTwoNamesIsAnAttribute) {
    const std::string use = "using Shop;\n[Audit]\nclass A { }\n[AuditAttribute]\nclass B { }\n";
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Trace.cs",
         "namespace Shop;\npublic class TraceAttribute : System.Attribute { }\n");
    spit(repo() / "Use.cs", use);
    start();
    const auto done = renamed("Trace");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("takes neither, and 2 places would say it"), std::string::npos) << done;
    EXPECT_NE(done.find("\n- Trace.cs:2  public class TraceAttribute"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "Use.cs"), use);
    const auto meant = renamed("Trace", R"(,"keep":["Trace.cs:2"])");
    EXPECT_TRUE(meant.starts_with("status: applied\n")) << meant;
    EXPECT_EQ(slurp(repo() / "Use.cs"),
              "using Shop;\n[Trace]\nclass A { }\n[Trace]\nclass B { }\n");
}

TEST_F(EngineMcpShortAttribute, IsAskedAboutWhereItsNewShortNameIsInUse) {
    const std::string use = "using Shop;\n[Trace]\nclass A { }\n";
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Trace.cs", "namespace Shop;\npublic class Trace : System.Attribute { }\n");
    spit(repo() / "Use.cs", use);
    start();
    const auto done = renamed("TraceAttribute");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("takes neither, and 1 place would say it"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "Audit.cs"), kAudit);
}

// A class that is no attribute is not what `[Trace]` says.
TEST_F(EngineMcpShortAttribute, IsNotAskedOfAClassThatIsNone) {
    spit(repo() / "Box.cs", "namespace Shop;\npublic class Box { }\n");
    spit(repo() / "Trace.cs",
         "namespace Shop;\npublic class TraceAttribute : System.Attribute { }\n");
    spit(repo() / "Use.cs", "using Shop;\n[Trace]\nclass A { Box box; }\n");
    start();
    const auto done = call("rename", R"({"handle":"Shop.Box","new_name":"Trace"})").text;
    EXPECT_TRUE(done.starts_with("status: preview\n")) << done;
    EXPECT_EQ(done.find("takes neither"), std::string::npos) << done;
}

TEST_F(EngineMcpShortAttribute, IsAskedAboutWhereItIsNotProven) {
    const std::string use = "namespace Web;\n[Audit]\nclass A { }\n"; // which namespace?
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Use.cs", use);
    start();
    const auto done = renamed("TraceAttribute");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("\n- Use.cs:2  [Audit]\n"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "Use.cs"), use);
    const auto all = renamed("TraceAttribute", R"(,"allow_heuristic":true)");
    EXPECT_TRUE(all.starts_with("status: applied\n")) << all;
    EXPECT_EQ(slurp(repo() / "Use.cs"), "namespace Web;\n[Trace]\nclass A { }\n") << all;
}

// An alias is a name that this file gives it.
TEST_F(EngineMcpShortAttribute, IsLeftWhereAnAliasIsCalledSo) {
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Use.cs", "using Audit = Shop.AuditAttribute;\n[Audit]\nclass A { }\n");
    start();
    const auto done = renamed("TraceAttribute");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "Use.cs"),
              "using Audit = Shop.TraceAttribute;\n[Audit]\nclass A { }\n")
        << done;
}

// Two of one name on a method: `[Audit]` is the one of its own namespace.
TEST_F(EngineMcpShortAttribute, IsLeftWhereItIsAnotherOfTheName) {
    const auto use = [](const std::string& name) {
        return "using Trail = Shop." + name +
               ";\nnamespace Web;\nclass A {\n  [Trail]\n  [Audit]\n  object F() {\n"
               "    return new Shop." +
               name + "();\n  }\n}\n";
    };
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Web.cs", "namespace Web;\npublic class AuditAttribute : System.Attribute { }\n");
    spit(repo() / "Use.cs", use("AuditAttribute"));
    start();
    const auto done = renamed("TraceAttribute");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "Use.cs"), use("TraceAttribute")) << done;
}

// The method makes one, which says nothing of what stands above it.
TEST_F(EngineMcpShortAttribute, IsAskedAboutBesideAProvenUse) {
    const std::string use = "namespace Desk;\nclass A {\n  [Audit]\n  object F() {\n"
                            "    return new Shop.AuditAttribute();\n  }\n}\n";
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Use.cs", use);
    start();
    const auto done = renamed("TraceAttribute");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("\n- Use.cs:3  [Audit]\n"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "Use.cs"), use);
}

TEST_F(EngineMcpShortAttribute, IsNotDeletedWhereItIsInUse) {
    spit(repo() / "Audit.cs", kAudit);
    spit(repo() / "Use.cs", "using Shop;\n[Audit]\nclass A { }\n");
    start();
    const auto done =
        call("edit_symbol", R"({"op":"delete","handle":"Shop.AuditAttribute","apply":true})").text;
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("Use.cs:2"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "Audit.cs"), kAudit);
}

} // namespace
} // namespace ulsp::test
