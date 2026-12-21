// Which C# compilation project (.csproj) compiles a file, and which namespaces a
// project's global usings put in scope, read from the project files as data: the
// XML reader, the MSBuild reading of a document, and the membership and scope
// answers. What a project file says that is not modelled answers `maybe`, never a
// guess either way.
#include "../../analysis/src/resolve/csharp_projects.hpp"
#include "../../analysis/src/resolve/xml.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis::resolve;

std::string sdk(const std::string& body, const std::string& name = "Microsoft.NET.Sdk") {
    return "<Project Sdk=\"" + name + "\">\n" + body + "\n</Project>\n";
}

CSharpProjects with(std::initializer_list<std::pair<std::string, std::string>> docs) {
    CSharpProjects p;
    for (const auto& [path, text] : docs) {
        EXPECT_TRUE(p.set(path, text)) << path;
    }
    return p;
}

TEST(Xml, ReadsElementsAttributesTextAndEntities) {
    const auto doc = read_xml("\xEF\xBB\xBF<?xml version=\"1.0\"?>\n<!-- c -->\n"
                              "<A x='1 &amp; 2'><B>t&lt;&#65;&#x42;</B><C/><![CDATA[<raw>]]></A>");
    ASSERT_TRUE(doc) << doc.error().what();
    const auto& a = doc.value();
    EXPECT_EQ(a.name, "A");
    EXPECT_EQ(a.attr("X"), "1 & 2") << "attribute names compare as MSBuild does: any case";
    ASSERT_EQ(a.children.size(), 2U);
    EXPECT_EQ(a.children[0].text, "t<AB");
    EXPECT_EQ(a.children[1].name, "C");
    EXPECT_EQ(a.text, "<raw>");
}

TEST(Xml, RefusesWhatItCannotRead) {
    for (const char* bad : {"", "<A>", "<A></B>", "<A x=1/>", "<A>&nope;</A>", "<A/><B/>",
                            "<!DOCTYPE A><A/>", "text"}) {
        EXPECT_FALSE(read_xml(bad)) << bad;
    }
    std::string deep;
    for (int i = 0; i < 10000; ++i) {
        deep += "<a>";
    }
    EXPECT_FALSE(read_xml(deep)) << "nesting is bounded, never a stack overflow";
}

TEST(CSharpProjects, KnowsItsDocuments) {
    EXPECT_TRUE(CSharpProjects::is_config("A/A.csproj"));
    EXPECT_TRUE(CSharpProjects::is_config("Directory.Build.props"));
    EXPECT_TRUE(CSharpProjects::is_config("src/Directory.Build.targets"));
    EXPECT_FALSE(CSharpProjects::is_config("A/A.cs"));
    EXPECT_FALSE(CSharpProjects::is_config("A/A.vbproj"));
}

TEST(CSharpProjects, AnSdkProjectCompilesEveryCsFileUnderItsDirectory) {
    const auto p = with({{"A/A.csproj", sdk("")}});
    EXPECT_EQ(p.member("A/A.csproj", "A/App.cs"), Tri::yes);
    EXPECT_EQ(p.member("A/A.csproj", "A/deep/er/App.cs"), Tri::yes);
    EXPECT_EQ(p.member("A/A.csproj", "A/bin/Debug/x.cs"), Tri::no);
    EXPECT_EQ(p.member("A/A.csproj", "A/obj/A.GlobalUsings.g.cs"), Tri::no);
    EXPECT_EQ(p.member("A/A.csproj", "A/sub/obj/x.cs"), Tri::yes) << "only the project's own obj/";
    EXPECT_EQ(p.member("A/A.csproj", "A/App.txt"), Tri::no);
    EXPECT_EQ(p.member("A/A.csproj", "B/App.cs"), Tri::no);
    EXPECT_EQ(p.member("A/A.csproj", "AB/App.cs"), Tri::no);
    EXPECT_EQ(p.member("A/A.csproj", "A/.hidden/x.cs"), Tri::maybe) << "hidden folders: unread";
}

TEST(CSharpProjects, ANestedProjectsFilesAreTheOuterOnesToo) {
    // MSBuild's default glob does not stop at another project: both compile them.
    auto p = with({{"O/O.csproj", sdk("")}, {"O/I/I.csproj", sdk("")}});
    EXPECT_EQ(p.member("O/O.csproj", "O/I/App.cs"), Tri::yes);
    EXPECT_EQ(p.member("O/I/I.csproj", "O/I/App.cs"), Tri::yes);
    ASSERT_TRUE(p.set("O/O.csproj", sdk("<ItemGroup><Compile Remove=\"I\\**\" /></ItemGroup>")));
    EXPECT_EQ(p.member("O/O.csproj", "O/I/App.cs"), Tri::no);
    EXPECT_EQ(p.member("O/O.csproj", "O/App.cs"), Tri::yes);
}

TEST(CSharpProjects, CompileItemsIncludeAndRemoveInOrder) {
    const auto p = with({{"A/A.csproj", sdk("<PropertyGroup><EnableDefaultCompileItems>false"
                                            "</EnableDefaultCompileItems></PropertyGroup>\n"
                                            "<ItemGroup>\n"
                                            "  <Compile Include=\"src/**/*.cs;../Shared/Link.cs\""
                                            " Exclude=\"src/gen/*.cs\" />\n"
                                            "  <Compile Remove=\"src/Old?.cs\" />\n"
                                            "</ItemGroup>")}});
    EXPECT_EQ(p.member("A/A.csproj", "A/App.cs"), Tri::no) << "defaults off";
    EXPECT_EQ(p.member("A/A.csproj", "A/src/x/App.cs"), Tri::yes);
    EXPECT_EQ(p.member("A/A.csproj", "A/src/App.cs"), Tri::yes) << "** matches no folder too";
    EXPECT_EQ(p.member("A/A.csproj", "A/src/gen/G.cs"), Tri::no);
    EXPECT_EQ(p.member("A/A.csproj", "A/src/Old1.cs"), Tri::no);
    EXPECT_EQ(p.member("A/A.csproj", "A/src/Old12.cs"), Tri::yes);
    EXPECT_EQ(p.member("A/A.csproj", "Shared/Link.cs"), Tri::yes) << "a linked file";
    EXPECT_EQ(p.member("A/A.csproj", "A/SRC/App.cs"), Tri::maybe)
        << "a match in another case only: Windows compiles it, Linux does not";
}

TEST(CSharpProjects, WhatItCannotEvaluateIsUnknown) {
    const auto p = with({
        {"C/C.csproj", sdk("<ItemGroup Condition=\"'$(X)'=='1'\">"
                           "<Compile Remove=\"Gen/**\" /></ItemGroup>")},
        {"P/P.csproj", sdk("<ItemGroup><Compile Remove=\"$(Out)/**\" /></ItemGroup>")},
        {"I/I.csproj", sdk("<Import Project=\"common.props\" />")},
        {"T/T.csproj", sdk("<Target Name=\"X\"><ItemGroup><Compile Remove=\"a.cs\" />"
                           "</ItemGroup></Target>")},
        {"D/D.csproj", sdk("<PropertyGroup><BaseOutputPath>out</BaseOutputPath></PropertyGroup>")},
        {"N/N.csproj", "<Project><ItemGroup><Compile Include=\"a.cs\" /></ItemGroup></Project>"},
    });
    EXPECT_EQ(p.member("C/C.csproj", "C/Gen/x.cs"), Tri::maybe) << "a condition";
    EXPECT_EQ(p.member("C/C.csproj", "C/App.cs"), Tri::yes);
    EXPECT_EQ(p.member("P/P.csproj", "P/App.cs"), Tri::maybe) << "a property";
    EXPECT_EQ(p.member("I/I.csproj", "I/App.cs"), Tri::maybe) << "an import";
    EXPECT_EQ(p.member("I/I.csproj", "X/App.cs"), Tri::maybe) << "an import may reach anywhere";
    EXPECT_EQ(p.member("T/T.csproj", "T/b.cs"), Tri::maybe) << "a target changes items at build";
    EXPECT_EQ(p.member("D/D.csproj", "D/App.cs"), Tri::maybe) << "an unmodelled default";
    EXPECT_EQ(p.member("N/N.csproj", "N/a.cs"), Tri::yes) << "no SDK: only what it lists";
    EXPECT_EQ(p.member("N/N.csproj", "N/b.cs"), Tri::no);
}

TEST(CSharpProjects, DirectoryBuildFilesApplyToTheProjectsBelowThem) {
    const auto p = with({{"Directory.Build.props",
                          "<Project><ItemGroup><Using Include=\"Ext\" /></ItemGroup></Project>"},
                         {"src/Directory.Build.props",
                          "<Project><PropertyGroup><ImplicitUsings>enable</ImplicitUsings>"
                          "</PropertyGroup></Project>"},
                         {"src/A/A.csproj", sdk("")},
                         {"B/B.csproj", sdk("")}});
    // Only the nearest Directory.Build.props is imported.
    EXPECT_EQ(p.scope("src/A/App.cs", "Ext", {}), Tri::no);
    EXPECT_EQ(p.scope("src/A/App.cs", "System.Linq", {}), Tri::yes);
    EXPECT_EQ(p.scope("B/App.cs", "Ext", {}), Tri::yes);
    EXPECT_EQ(p.scope("B/App.cs", "System.Linq", {}), Tri::no);
}

TEST(CSharpProjects, UsingItemsAndImplicitUsings) {
    const auto p = with({
        {"A/A.csproj", sdk("<PropertyGroup><ImplicitUsings>enable</ImplicitUsings></PropertyGroup>"
                           "<ItemGroup><Using Include=\"Ext;More\" /><Using Remove=\"System.IO\" />"
                           "<Using Include=\"Al\" Alias=\"X\" /></ItemGroup>")},
        {"W/W.csproj", sdk("<PropertyGroup><ImplicitUsings>true</ImplicitUsings></PropertyGroup>",
                           "Microsoft.NET.Sdk.Web")},
        {"R/R.csproj", sdk("<PropertyGroup><ImplicitUsings>enable</ImplicitUsings></PropertyGroup>",
                           "Microsoft.NET.Sdk.Razor")},
        {"S/S.csproj", sdk("<ItemGroup><Using Include=\"Ext.X\" Static=\"true\" /></ItemGroup>")},
        {"C/C.csproj", sdk("<ItemGroup Condition=\"'$(X)'=='1'\"><Using Include=\"Ext\" />"
                           "</ItemGroup>")},
    });
    EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::yes);
    EXPECT_EQ(p.scope("A/App.cs", "More", {}), Tri::yes);
    EXPECT_EQ(p.scope("A/App.cs", "System.Linq", {}), Tri::yes);
    EXPECT_EQ(p.scope("A/App.cs", "System.IO", {}), Tri::no);
    EXPECT_EQ(p.scope("A/App.cs", "Al", {}), Tri::no) << "an alias brings no extension";
    EXPECT_EQ(p.scope("A/App.cs", "Microsoft.Extensions.Hosting", {}), Tri::no);
    EXPECT_EQ(p.scope("W/App.cs", "Microsoft.Extensions.DependencyInjection", {}), Tri::yes);
    EXPECT_EQ(p.scope("W/App.cs", "Ext", {}), Tri::no);
    EXPECT_EQ(p.scope("R/App.cs", "Ext", {}), Tri::maybe) << "an SDK whose list is not known";
    EXPECT_EQ(p.scope("S/App.cs", "Ext", {}), Tri::maybe) << "a static using is not modelled";
    EXPECT_EQ(p.scope("C/App.cs", "Ext", {}), Tri::maybe) << "a condition";
}

TEST(CSharpProjects, AGlobalUsingInASourceFileHoldsInItsOwnProjects) {
    const std::vector<std::string_view> in_a{"A/GlobalUsings.cs"};
    const auto p = with({{"A/A.csproj", sdk("")}, {"B/B.csproj", sdk("")}});
    EXPECT_EQ(p.scope("A/App.cs", "Ext", in_a), Tri::yes);
    EXPECT_EQ(p.scope("B/App.cs", "Ext", in_a), Tri::no);
    EXPECT_EQ(p.scope("Tools/Script.cs", "Ext", in_a), Tri::maybe) << "in no project";
    EXPECT_EQ(p.scope("Tools/Script.cs", "Ext", {}), Tri::no);
    const std::vector<std::string_view> outside{"Tools/GlobalUsings.cs"};
    EXPECT_EQ(p.scope("A/App.cs", "Ext", outside), Tri::no) << "compiled by no project";
    // Nested, no Remove: in both, and only the outer has it.
    const auto n = with({{"O/O.csproj", sdk("")}, {"O/I/I.csproj", sdk("")}});
    const std::vector<std::string_view> outer{"O/GlobalUsings.cs"};
    EXPECT_EQ(n.scope("O/I/App.cs", "Ext", outer), Tri::maybe);
    EXPECT_EQ(n.scope("O/App.cs", "Ext", outer), Tri::yes);
}

TEST(CSharpProjects, NoProjectFileAnswersAsBefore) {
    const CSharpProjects p;
    const std::vector<std::string_view> some{"GlobalUsings.cs"};
    EXPECT_EQ(p.scope("App.cs", "Ext", some), Tri::maybe);
    EXPECT_EQ(p.scope("App.cs", "Ext", {}), Tri::no);
}

TEST(CSharpProjects, AnUnreadableProjectFileIsAProjectOfUnknownContent) {
    CSharpProjects p;
    EXPECT_FALSE(p.set("A/A.csproj", "<Project"));
    EXPECT_EQ(p.member("A/A.csproj", "A/App.cs"), Tri::maybe);
    EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::maybe);
    p.remove("A/A.csproj");
    EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::no);
}

} // namespace
