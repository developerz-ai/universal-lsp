// A C# `global using` holds in every file of its own compilation project, and only
// there: with the project files (.csproj, Directory.Build.props/.targets) read, an
// extension method in scope through one is certain in its project's files and out
// of scope in another project's (a candidate there, as any extension no using shows,
// and never beside a member that applies). A file whose project is not known keeps
// it a candidate, beside a member too. A changed project file answers as a fresh
// index would.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using Files = std::map<std::string, std::string>;

std::string calls_in(const CodeGraph& g, const std::string& from) {
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.starts_with(from + " -calls")) {
            out += line.substr(from.size() + 1) + "\n";
        }
    }
    return out;
}

std::string calls(const Files& files, const std::string& from) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return calls_in(g, from);
}

const char* const kSdk = "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n";
/// A project that references Lib's: what Lib declares public is seen in it.
const char* const kSeesLib = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                             "<ProjectReference Include=\"..\\Lib\\Lib.csproj\" />"
                             "</ItemGroup></Project>\n";
const char* const kCertain = "-calls[resolved]-> Lib/Ext/X.cs:Ext.X.Shout\n";
const char* const kCandidate = "-calls_candidate[heuristic of 1]-> Lib/Ext/X.cs:Ext.X.Shout\n";

std::string caller(const std::string& space) {
    return "using Shop;\nnamespace " + space + " { class A { void F(Store s) { s.Shout(); } } }\n";
}

/// Lib/ holds Store and the extension; A/ and B/ are two more projects, both referencing Lib.
Files two_projects() {
    return {
        {"Lib/Lib.csproj", kSdk},
        {"Lib/Shop/Store.cs", "namespace Shop { public class Store { public void Get() {} } }\n"},
        {"Lib/Ext/X.cs",
         "using Shop;\nnamespace Ext {\n"
         "  public static class X { public static void Shout(this Store s) {} }\n}\n"},
        {"A/A.csproj", kSeesLib},
        {"A/GlobalUsings.cs", "global using Ext;\n"},
        {"A/App.cs", caller("AppA")},
        {"B/B.csproj", kSeesLib},
        {"B/App.cs", caller("AppB")}};
}

// Test projects name their helpers so: `global using Shop.Tests.Support;`.
TEST(CSharpProjectScope, AGlobalUsingShowsTheTypesOfItsNamespace) {
    const auto edges_of = [](const Files& files, const std::string& from) {
        CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, files);
        std::string out;
        for (const auto& line : g.dump_edges()) {
            if (line.starts_with(from + " -") && line.find("Support") != std::string::npos) {
                out += line.substr(from.size() + 1) + "\n";
            }
        }
        return out;
    };
    const std::string body = "class LogTests { void Run() { var s = new Sink(); s.Emit(); } }\n";
    Files files{{"T/T.csproj", kSdk},
                {"T/GlobalUsings.cs", "global using Shop.Tests.Support;\n"},
                {"T/Support/Sink.cs", "namespace Shop.Tests.Support;\n"
                                      "class Sink { public void Emit() {} class Inner {} }\n"},
                {"T/Core/LogTests.cs", "namespace Shop.Tests.Core;\n" + body},
                {"T/Core/Nested.cs", "namespace Shop.Tests.Core;\n"
                                     "class Nested { void Run() { new Inner(); } }\n"},
                {"U/U.csproj", kSdk},
                {"U/LogTests.cs", "namespace Shop.Others;\n" + body}};
    const std::string certain =
        "-calls[resolved]-> T/Support/Sink.cs:Shop.Tests.Support.Sink.Emit\n"
        "-instantiates[resolved]-> T/Support/Sink.cs:Shop.Tests.Support.Sink\n";
    EXPECT_EQ(edges_of(files, "T/Core/LogTests.cs:Shop.Tests.Core.LogTests.Run"), certain);
    EXPECT_EQ(edges_of(files, "T/Core/Nested.cs:Shop.Tests.Core.Nested.Run"), "")
        << "a type in a type of the namespace";
    EXPECT_EQ(edges_of(files, "U/LogTests.cs:Shop.Others.LogTests.Run").find("[resolved]"),
              std::string::npos)
        << "another project's using";
    // The namespace's own type of the name comes first.
    files["T/Core/Sink.cs"] = "namespace Shop.Tests.Core;\nclass Sink { public void Emit() {} }\n";
    EXPECT_EQ(edges_of(files, "T/Core/LogTests.cs:Shop.Tests.Core.LogTests.Run"), "");
}

TEST(CSharpProjectScope, AGlobalUsingIsCertainInItsProjectAndOutOfScopeInAnother) {
    auto files = two_projects();
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCertain);
    EXPECT_EQ(calls(files, "B/App.cs:AppB.A.F"), kCandidate) << "C# does not bind it in B";
    // Beside a member that applies: out of scope in B, the member is what it means;
    // in scope in A, the arguments decide.
    files["Lib/Shop/Store.cs"] =
        "namespace Shop { public class Store { public void Shout(int n = 0) {} } }\n";
    files.emplace("Tools/Script.cs", caller("Tools"));
    EXPECT_EQ(calls(files, "B/App.cs:AppB.A.F"),
              "-calls[resolved]-> Lib/Shop/Store.cs:Shop.Store.Shout\n");
    for (const auto* from : {"A/App.cs:AppA.A.F", "Tools/Script.cs:Tools.A.F"}) {
        EXPECT_EQ(calls(files, from).find("-calls["), std::string::npos) << calls(files, from);
        EXPECT_NE(calls(files, from).find("Ext.X.Shout"), std::string::npos) << from;
    }
}

TEST(CSharpProjectScope, OneProjectAtTheRootIsCertain) {
    Files files = two_projects();
    for (const auto* p : {"Lib/Lib.csproj", "A/A.csproj", "B/B.csproj"}) {
        files.erase(p);
    }
    files.emplace("All.csproj", kSdk);
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCertain);
    EXPECT_EQ(calls(files, "B/App.cs:AppB.A.F"), kCertain);
}

TEST(CSharpProjectScope, AFileInNoProjectKeepsACandidate) {
    auto files = two_projects();
    files.emplace("Tools/Script.cs", caller("Tools"));
    EXPECT_EQ(calls(files, "Tools/Script.cs:Tools.A.F"), kCandidate);
}

TEST(CSharpProjectScope, ANestedProjectIsCompiledByTheOuterUnlessRemoved) {
    auto files = two_projects();
    files.emplace("A/Inner/Inner.csproj", kSdk);
    files.emplace("A/Inner/App.cs", caller("Inner"));
    // A compiles A/Inner/App.cs too (with the using), Inner (without): it depends.
    EXPECT_EQ(calls(files, "A/Inner/App.cs:Inner.A.F"), kCandidate);
    files["A/A.csproj"] = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                          "<ProjectReference Include=\"../Lib/Lib.csproj\" />"
                          "<Compile Remove=\"Inner/**\" /></ItemGroup></Project>\n";
    EXPECT_EQ(calls(files, "A/Inner/App.cs:Inner.A.F"), kCandidate) << "Inner's alone: no using";
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCertain);
}

TEST(CSharpProjectScope, ACompileRemoveTakesTheFileOutOfItsProject) {
    auto files = two_projects();
    files["A/A.csproj"] = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                          "<Compile Remove=\"GlobalUsings.cs\" /></ItemGroup></Project>\n";
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCandidate) << "no using is compiled";
    files["A/A.csproj"] = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                          "<Compile Remove=\"App.cs\" /></ItemGroup></Project>\n";
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCandidate) << "App.cs is in no project now";
}

TEST(CSharpProjectScope, AUsingItemOrImplicitUsingsOfTheProject) {
    auto files = two_projects();
    files.erase("A/GlobalUsings.cs");
    files["B/B.csproj"] = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                          "<ProjectReference Include=\"../Lib/Lib.csproj\" />"
                          "<Using Include=\"Ext\" /></ItemGroup></Project>\n";
    EXPECT_EQ(calls(files, "B/App.cs:AppB.A.F"), kCertain);
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCandidate);
    // An extension written in a namespace the SDK's implicit usings name.
    files["Lib/Ext/X.cs"] =
        "using Shop;\nnamespace System.Linq {\n"
        "  public static class X { public static void Shout(this Store s) {} }\n"
        "}\n";
    files["A/A.csproj"] = "<Project Sdk=\"Microsoft.NET.Sdk\"><PropertyGroup>"
                          "<ImplicitUsings>enable</ImplicitUsings></PropertyGroup><ItemGroup>"
                          "<ProjectReference Include=\"../Lib/Lib.csproj\" /></ItemGroup>"
                          "</Project>\n";
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"),
              "-calls[resolved]-> Lib/Ext/X.cs:System.Linq.X.Shout\n");
    EXPECT_EQ(calls(files, "B/App.cs:AppB.A.F"),
              "-calls_candidate[heuristic of 1]-> Lib/Ext/X.cs:System.Linq.X.Shout\n");
}

TEST(CSharpProjectScope, AProjectFileThatImportsMoreKeepsACandidate) {
    auto files = two_projects();
    files["A/A.csproj"] = "<Project Sdk=\"Microsoft.NET.Sdk\">"
                          "<Import Project=\"../common.props\" /></Project>\n";
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCandidate);
    EXPECT_EQ(calls(files, "B/App.cs:AppB.A.F"), kCandidate)
        << "what A imports may compile B's files too";
}

// C# sees another project's declarations only through a reference to it: one in
// scope by its namespace but declared in a project the caller's does not reference
// (or references in a way not modelled) is a candidate, never certain.
TEST(CSharpProjectScope, AnExtensionInAProjectNotReferencedIsACandidate) {
    auto files = two_projects();
    files["A/A.csproj"] = kSdk;
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCandidate) << "a global using, no reference";
    files["A/App.cs"] = "using Ext;\n" + caller("AppA");
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCandidate) << "a using, no reference";
    files["A/A.csproj"] = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                          "<ProjectReference Include=\"../Lib/Lib.csproj\""
                          " ReferenceOutputAssembly=\"false\" /></ItemGroup></Project>\n";
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCandidate) << "a build order, no reference";
    files["A/A.csproj"] = kSeesLib;
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCertain);
    files["Lib/Ext/X.cs"] =
        "using Shop;\nnamespace Ext {\n"
        "  internal static class X { internal static void Shout(this Store s) {} }\n}\n";
    EXPECT_EQ(calls(files, "A/App.cs:AppA.A.F"), kCandidate)
        << "internal: another assembly sees it only through InternalsVisibleTo";
    files.emplace("Lib/Use.cs", "using Ext;\n" + caller("InLib"));
    EXPECT_EQ(calls(files, "Lib/Use.cs:InLib.A.F"), kCertain) << "its own project's";
}

// Every call to an extension asks once per file and namespace whether a global
// using holds: N calls under N holders in another project are not N * N checks.
TEST(CSharpProjectScope, TheScopeOfAGlobalUsingIsAskedOncePerFile) {
    const auto examined = [](std::size_t calls_made) {
        auto files = two_projects();
        files.erase("A/GlobalUsings.cs");
        for (std::size_t i = 0; i < 40; ++i) {
            files.emplace("B/G" + std::to_string(i) + ".cs", "global using Ext;\n");
        }
        std::string body;
        for (std::size_t i = 0; i < calls_made; ++i) {
            body += "s.Shout(); ";
        }
        files["A/App.cs"] =
            "using Shop;\nnamespace AppA { class A { void F(Store s) { " + body + "} } }\n";
        CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, files);
        return g.resolver().stats().candidates_examined;
    };
    const auto one = examined(1);
    const auto many = examined(41);
    EXPECT_LT(many - one, 40U * 40U / 4) << one << " then " << many;
}

// A project file added, changed or removed answers as a fresh index of the same
// files: every file re-resolves on a config change.
TEST(CSharpProjectScope, AChangedProjectFileChangesTheAnswer) {
    auto files = two_projects();
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    ASSERT_EQ(calls_in(g, "A/App.cs:AppA.A.F"), kCertain);
    const auto same_as_fresh = [&](const char* step) {
        CodeGraph fresh{parse::LanguageRegistry::builtin()};
        test::load(fresh, files);
        EXPECT_EQ(g.dump_edges(), fresh.dump_edges()) << step;
    };
    files["A/A.csproj"] = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                          "<Compile Remove=\"GlobalUsings.cs\" /></ItemGroup></Project>\n";
    test::feed(g, "A/A.csproj", files["A/A.csproj"]);
    g.settle();
    EXPECT_EQ(calls_in(g, "A/App.cs:AppA.A.F"), kCandidate);
    same_as_fresh("changed");
    g.remove_config("A/A.csproj");
    g.settle();
    files.erase("A/A.csproj");
    EXPECT_EQ(calls_in(g, "A/App.cs:AppA.A.F"), kCandidate);
    same_as_fresh("removed");
    files.emplace("A/A.csproj", kSeesLib);
    test::feed(g, "A/A.csproj", kSeesLib);
    g.settle();
    EXPECT_EQ(calls_in(g, "A/App.cs:AppA.A.F"), kCertain);
    same_as_fresh("added");
    files.emplace("Directory.Build.props", "<Project><Import Project=\"x.props\" /></Project>\n");
    test::feed(g, "Directory.Build.props", files["Directory.Build.props"]);
    g.settle();
    EXPECT_EQ(calls_in(g, "A/App.cs:AppA.A.F"), kCandidate);
    same_as_fresh("a Directory.Build.props");
}

} // namespace
