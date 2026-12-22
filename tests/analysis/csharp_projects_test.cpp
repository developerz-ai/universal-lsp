// Which C# compilation project (.csproj) compiles a file, and which namespaces a
// project's global usings put in scope, read from the project files as data: the
// XML reader, the MSBuild reading of a document, and the membership and scope
// answers. What a project file says that is not modelled answers `maybe`, never a
// guess either way.
#include "../../analysis/src/resolve/csharp_projects.hpp"
#include "../../analysis/src/resolve/xml.hpp"
#include "process_cpu.hpp"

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
    auto p = with({{"A/A.csproj", sdk("")}});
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
    auto p = with({{"A/A.csproj", sdk("<PropertyGroup><EnableDefaultCompileItems>false"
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
    auto p = with({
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

TEST(CSharpProjects, ARelocatedOutputFolderIsNoLongerExcluded) {
    // DefaultItemExcludes holds $(BaseOutputPath)/** and $(BaseIntermediateOutputPath)/**:
    // moved, the project's bin/ and obj/ are globbed like any folder.
    auto p = with({{"D/D.csproj", sdk("<PropertyGroup><BaseOutputPath>out/</BaseOutputPath>"
                                      "<BaseIntermediateOutputPath>o/"
                                      "</BaseIntermediateOutputPath></PropertyGroup>")},
                   {"E/E.csproj", sdk("<PropertyGroup><BaseOutputPath>out/</BaseOutputPath>"
                                      "</PropertyGroup>")}});
    EXPECT_EQ(p.member("D/D.csproj", "D/bin/GlobalUsings.cs"), Tri::maybe);
    EXPECT_EQ(p.member("D/D.csproj", "D/obj/GlobalUsings.cs"), Tri::maybe);
    EXPECT_EQ(p.member("E/E.csproj", "E/bin/GlobalUsings.cs"), Tri::maybe);
    EXPECT_EQ(p.member("E/E.csproj", "E/obj/GlobalUsings.cs"), Tri::no) << "obj/ not moved";
}

TEST(CSharpProjects, ATargetActsAfterEveryEvaluatedItem) {
    // A target runs at build time: an include later in the document does not undo it.
    auto p =
        with({{"A/A.csproj", sdk("<Target Name=\"X\" BeforeTargets=\"CoreCompile\"><ItemGroup>"
                                 "<Compile Remove=\"GlobalUsings.cs\" /><Using Remove=\"Ext\" />"
                                 "</ItemGroup></Target>\n"
                                 "<ItemGroup><Compile Include=\"GlobalUsings.cs\" />"
                                 "<Using Include=\"Ext\" /></ItemGroup>")}});
    EXPECT_EQ(p.member("A/A.csproj", "A/GlobalUsings.cs"), Tri::maybe);
    EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::maybe);
}

TEST(CSharpProjects, TheImportSwitchesOfTheDirectoryBuildFiles) {
    // One workspace per project: a Directory.Build file of unknown content may compile
    // any file, the other projects' too.
    const auto scope_with = [](const std::string& project, std::string_view space) {
        auto p = with({{"Directory.Build.targets",
                        "<Project><ItemGroup><Using Include=\"Ext\" /></ItemGroup></Project>"},
                       {"Directory.Build.props",
                        "<Project><ItemGroup><Using Include=\"Props\" /></ItemGroup></Project>"},
                       {"A/A.csproj", project}});
        return p.scope("A/App.cs", space, {});
    };
    const auto set = [](const std::string& name, const std::string& value) {
        return sdk("<PropertyGroup><" + name + ">" + value + "</" + name + "></PropertyGroup>");
    };
    EXPECT_EQ(scope_with(sdk(""), "Ext"), Tri::yes);
    EXPECT_EQ(scope_with(sdk(""), "Props"), Tri::yes);
    EXPECT_EQ(scope_with(set("ImportDirectoryBuildTargets", "false"), "Ext"), Tri::no)
        << "not imported";
    EXPECT_EQ(scope_with(set("ImportDirectoryBuildTargets", "false"), "Props"), Tri::yes);
    EXPECT_EQ(scope_with(set("ImportDirectoryBuildTargets", "$(X)"), "Ext"), Tri::maybe)
        << "a computed switch";
    EXPECT_EQ(scope_with(set("ImportDirectoryBuildTargets", "True"), "Ext"), Tri::yes)
        << "MSBuild compares in any case";
    EXPECT_EQ(scope_with(set("DirectoryBuildTargetsPath", "x.targets"), "Ext"), Tri::maybe)
        << "another file is imported";
    EXPECT_EQ(scope_with(set("ImportDirectoryBuildProps", "false"), "Props"), Tri::maybe)
        << "read only where Sdk.props is imported after it";
    const auto none = "<Project><ItemGroup><Compile Include=\"App.cs\" /></ItemGroup></Project>";
    EXPECT_EQ(scope_with(none, "Ext"), Tri::no) << "no SDK: nothing imports either file";
    EXPECT_EQ(scope_with(none, "Props"), Tri::no);
}

TEST(CSharpProjects, UsingItemMetadataAndExclusions) {
    auto p = with({
        {"A/A.csproj",
         sdk("<ItemGroup>"
             "<Using Include=\"Ext;More\" Exclude=\"Ext\" />"
             "<Using Include=\"Al\"><Alias>X</Alias></Using>"
             "<Using Include=\"NoSt\"><Static>false</Static></Using>"
             "<Using Include=\"Cond\"><Alias Condition=\"'$(X)'=='1'\">X</Alias></Using>"
             "<Using Include=\"Computed\" Alias=\"$(A)\" />"
             "<Using Include=\"Plain\" Alias=\"\" />"
             "<Using Include=\"Up\" /><Using Update=\"Up\" Alias=\"U\" />"
             "</ItemGroup>")},
        {"W/W.csproj", sdk("<ItemGroup><Using Include=\"Ex*\" /></ItemGroup>")},
        {"S/S.csproj", sdk("<ItemGroup><Using Include=\"St.C\"><Static>true</Static></Using>"
                           "</ItemGroup>")},
        {"D/D.csproj",
         sdk("<ItemDefinitionGroup><Using><Alias>X</Alias></Using>"
             "</ItemDefinitionGroup><ItemGroup><Using Include=\"Ext\" /></ItemGroup>")},
    });
    EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::no) << "excluded";
    EXPECT_EQ(p.scope("A/App.cs", "More", {}), Tri::yes);
    EXPECT_EQ(p.scope("A/App.cs", "Al", {}), Tri::no) << "an alias, as a child element";
    EXPECT_EQ(p.scope("S/App.cs", "St", {}), Tri::maybe) << "a static using: C's extensions";
    EXPECT_EQ(p.scope("A/App.cs", "NoSt", {}), Tri::yes);
    EXPECT_EQ(p.scope("A/App.cs", "Cond", {}), Tri::maybe) << "an alias perhaps";
    EXPECT_EQ(p.scope("A/App.cs", "Computed", {}), Tri::maybe);
    EXPECT_EQ(p.scope("A/App.cs", "Plain", {}), Tri::yes) << "an empty alias is none";
    EXPECT_EQ(p.scope("A/App.cs", "Up", {}), Tri::maybe) << "an Update may make it an alias";
    EXPECT_EQ(p.scope("W/App.cs", "Exact", {}), Tri::maybe) << "a wildcard is a file glob";
    EXPECT_EQ(p.scope("D/App.cs", "Ext", {}), Tri::maybe) << "every Using item has an alias";
}

TEST(CSharpProjects, AnUpdateMayTurnOnAnItemAnAliasLeftOut) {
    // `Alias=""` on an Update clears the alias the Include gave: MSBuild emits
    // `global using Ext;`. Which items the Update reaches is not modelled: maybe.
    const auto scope_of = [](const std::string& items, const std::string& space) {
        auto p = with({{"A/A.csproj", sdk("<ItemGroup>" + items + "</ItemGroup>")}});
        return p.scope("A/App.cs", space, {});
    };
    EXPECT_EQ(
        scope_of("<Using Include=\"Ext\" Alias=\"E\" /><Using Update=\"Ext\" Alias=\"\" />", "Ext"),
        Tri::maybe);
    EXPECT_EQ(scope_of("<Using Include=\"Ext\" Alias=\"E\" />"
                       "<Using Update=\"Ext\"><Alias>$(A)</Alias></Using>",
                       "Ext"),
              Tri::maybe)
        << "an alias computed";
    EXPECT_EQ(scope_of("<Using Include=\"Ext\" Alias=\"E\" /><Using Update=\"Other\" Alias=\"\" />",
                       "Ext"),
              Tri::no)
        << "an Update of another item";
    // Across documents: the Include in Directory.Build.props, the Update in the project.
    auto p = with({{"Directory.Build.props", "<Project><ItemGroup><Using Include=\"Ext\" "
                                             "Alias=\"E\" /></ItemGroup></Project>"},
                   {"A/A.csproj", sdk("<ItemGroup><Using Update=\"Ext\" Alias=\"\" />"
                                      "</ItemGroup>")}});
    EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::maybe);
    // A ProjectReference left out as a build order, turned back into a reference.
    auto r = with({{"Lib/Lib.csproj", sdk("")},
                   {"A/A.csproj", sdk("<ItemGroup><ProjectReference Include=\"../Lib/Lib.csproj\" "
                                      "ReferenceOutputAssembly=\"false\" />"
                                      "<ProjectReference Update=\"../Lib/Lib.csproj\" "
                                      "ReferenceOutputAssembly=\"true\" /></ItemGroup>")}});
    EXPECT_EQ(r.visible("A/App.cs", "Lib/X.cs", false), Tri::maybe);
}

TEST(CSharpProjects, ATargetsPropertyIsSetAfterTheImports) {
    // A target runs at build time: its properties decide no import and no item.
    auto p =
        with({{"Directory.Build.targets",
               "<Project><ItemGroup><Using Include=\"Ext\" /></ItemGroup></Project>"},
              {"A/A.csproj", sdk("<Target Name=\"T\"><PropertyGroup>"
                                 "<ImportDirectoryBuildTargets>false</ImportDirectoryBuildTargets>"
                                 "<ImplicitUsings>disable</ImplicitUsings>"
                                 "<EnableDefaultCompileItems>false</EnableDefaultCompileItems>"
                                 "</PropertyGroup></Target>")}});
    EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::yes);
    EXPECT_EQ(p.member("A/A.csproj", "A/App.cs"), Tri::yes);
}

// Whether a compilation sees another project's declaration is asked of the project's
// references, indexed by path: the work does not grow with the projects that are not
// referenced. N projects compile one linked file and reference the same library,
// the last project in order: scanning every project for each of them was N*N. Measured in CPU time.
TEST(CSharpProjects, SeeingThroughAReferenceDoesNotScanEveryProject) {
    const auto cpu_seconds = [](int projects) {
        CSharpProjects p;
        EXPECT_TRUE(p.set("Z/Lib.csproj", sdk("")));
        for (int i = 0; i < projects; ++i) {
            const auto n = "P" + std::to_string(i);
            EXPECT_TRUE(p.set(n + "/" + n + ".csproj",
                              sdk("<ItemGroup><Compile Include=\"../Shared/Caller.cs\" />"
                                  "<ProjectReference Include=\"../Z/Lib.csproj\" />"
                                  "</ItemGroup>")));
        }
        EXPECT_EQ(p.visible("Shared/Caller.cs", "Z/X.cs", false), Tri::yes); // links
        return ulsp::test::cpu_seconds_per_call(
            [&] { EXPECT_EQ(p.visible("Shared/Caller.cs", "Z/X.cs", false), Tri::yes); });
    };
    // 200 and up, past where the projects fit in cache: 50 against 100 costs 3x on its own.
    const double few = cpu_seconds(200);
    const double many = cpu_seconds(1600);
    // Linear, 8x the projects cost 8x; the scan this replaced measured 64x.
    EXPECT_LE(many, 16 * few) << "1600 projects cost " << many << " s of CPU, 200 cost " << few
                              << " s";
}

TEST(MsBuildGlob, ALongPatternOrPathIsBoundedNotRecursedInto) {
    std::string pattern;
    for (int i = 0; i < 5000; ++i) {
        pattern += "**/";
    }
    pattern += "*.cs";
    std::string path;
    for (int i = 0; i < 2000; ++i) {
        path += "d/";
    }
    path += "x.cs";
    EXPECT_EQ(glob_matches(pattern, path), Tri::maybe) << "past the budget: not known";
    EXPECT_EQ(glob_matches("**/" + path, path), Tri::maybe);
    EXPECT_EQ(glob_matches(path, path), Tri::yes) << "a fixed prefix costs no budget";
    EXPECT_EQ(glob_matches("e/" + pattern, path), Tri::no) << "the prefix decides first";
    EXPECT_EQ(glob_matches("D/**/*.cs", "d/x/x.cs"), Tri::maybe) << "a prefix in another case";
    EXPECT_EQ(glob_matches("d/**/*.cs", "d/x/y/x.cs"), Tri::yes);
    EXPECT_EQ(glob_matches("d/*/*.cs", "d/x/y/x.cs"), Tri::no);
}

TEST(CSharpProjects, DirectoryBuildFilesApplyToTheProjectsBelowThem) {
    auto p = with({{"Directory.Build.props",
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
    auto p = with({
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
    auto p = with({{"A/A.csproj", sdk("")}, {"B/B.csproj", sdk("")}});
    EXPECT_EQ(p.scope("A/App.cs", "Ext", in_a), Tri::yes);
    EXPECT_EQ(p.scope("B/App.cs", "Ext", in_a), Tri::no);
    EXPECT_EQ(p.scope("Tools/Script.cs", "Ext", in_a), Tri::maybe) << "in no project";
    EXPECT_EQ(p.scope("Tools/Script.cs", "Ext", {}), Tri::no);
    const std::vector<std::string_view> outside{"Tools/GlobalUsings.cs"};
    EXPECT_EQ(p.scope("A/App.cs", "Ext", outside), Tri::no) << "compiled by no project";
    // Nested, no Remove: in both, and only the outer has it.
    auto n = with({{"O/O.csproj", sdk("")}, {"O/I/I.csproj", sdk("")}});
    const std::vector<std::string_view> outer{"O/GlobalUsings.cs"};
    EXPECT_EQ(n.scope("O/I/App.cs", "Ext", outer), Tri::maybe);
    EXPECT_EQ(n.scope("O/App.cs", "Ext", outer), Tri::yes);
}

TEST(CSharpProjects, AnotherProjectsDeclarationIsSeenThroughAProjectReference) {
    const std::string ref = "<ItemGroup><ProjectReference Include=\"..\\Lib\\Lib.csproj\"";
    auto p = with({{"Lib/Lib.csproj", sdk("")},
                   {"A/A.csproj", sdk(ref + " /></ItemGroup>")},
                   {"B/B.csproj", sdk("")},
                   {"C/C.csproj", sdk(ref + "><ReferenceOutputAssembly>false"
                                            "</ReferenceOutputAssembly></ProjectReference>"
                                            "</ItemGroup>")},
                   {"D/D.csproj", sdk(ref + " Aliases=\"L\" /></ItemGroup>")},
                   {"E/E.csproj", sdk(ref + " Condition=\"'$(X)'=='1'\" /></ItemGroup>")},
                   {"F/F.csproj", sdk(ref + " /></ItemGroup><Target Name=\"T\"><ItemGroup>"
                                            "<ProjectReference Remove=\"@(ProjectReference)\" />"
                                            "</ItemGroup></Target>")}});
    EXPECT_EQ(p.visible("A/App.cs", "Lib/X.cs", false), Tri::yes);
    EXPECT_EQ(p.visible("A/App.cs", "Lib/X.cs", true), Tri::maybe) << "internal";
    EXPECT_EQ(p.visible("A/App.cs", "A/Other.cs", true), Tri::yes) << "its own assembly";
    EXPECT_EQ(p.visible("B/App.cs", "Lib/X.cs", false), Tri::maybe) << "no reference read";
    EXPECT_EQ(p.visible("C/App.cs", "Lib/X.cs", false), Tri::maybe) << "a build order only";
    EXPECT_EQ(p.visible("D/App.cs", "Lib/X.cs", false), Tri::maybe) << "an extern alias";
    EXPECT_EQ(p.visible("E/App.cs", "Lib/X.cs", false), Tri::maybe) << "a condition";
    EXPECT_EQ(p.visible("F/App.cs", "Lib/X.cs", false), Tri::maybe) << "a target";
    EXPECT_EQ(p.visible("Tools/S.cs", "Lib/X.cs", false), Tri::maybe) << "in no project";
    EXPECT_EQ(p.visible("Tools/S.cs", "Tools/S.cs", true), Tri::yes) << "the same file";
    CSharpProjects none;
    EXPECT_EQ(none.visible("A/App.cs", "Lib/X.cs", true), Tri::yes) << "one compilation";
}

TEST(CSharpProjects, NoProjectFileAnswersAsBefore) {
    CSharpProjects p;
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
