// What an MSBuild `Update` (and an item definition, a default for every item) does to
// a Using or a ProjectReference: it changes the metadata of items that exist, never
// creates one, and a change that may make a using static (C's extensions, of any
// namespace) is not modelled: maybe, never a certain no.
#include "../../analysis/src/resolve/csharp_projects.hpp"
#include "process_cpu.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis::resolve;

std::string sdk(const std::string& body) {
    return "<Project Sdk=\"Microsoft.NET.Sdk\">\n" + body + "\n</Project>\n";
}

Tri scope_of(const std::string& items, const std::string& space) {
    CSharpProjects p;
    EXPECT_TRUE(p.set("A/A.csproj", sdk("<ItemGroup>" + items + "</ItemGroup>")));
    return p.scope("A/App.cs", space, {});
}

TEST(CSharpProjectUpdates, AnUpdateOfNoItemCreatesNone) {
    EXPECT_EQ(scope_of("<Using Update=\"Ext\" Alias=\"\" />", "Ext"), Tri::no);
    EXPECT_EQ(scope_of("<Using Update=\"Ext\" Static=\"false\" />", "Ext"), Tri::no);
    EXPECT_EQ(
        scope_of("<Using Update=\"Ext\" Alias=\"\" /><Using Include=\"Ext\" Alias=\"E\" />", "Ext"),
        Tri::no)
        << "an Update reaches only the items before it";
    EXPECT_EQ(scope_of("<Using Include=\"Ext\" Alias=\"E\" /><Using Remove=\"Ext\" />"
                       "<Using Update=\"Ext\" Alias=\"\" />",
                       "Ext"),
              Tri::no)
        << "removed before the Update";
    EXPECT_EQ(
        scope_of("<Using Include=\"Ext\" Alias=\"E\" /><Using Update=\"Ext\" Alias=\"\" />", "Ext"),
        Tri::maybe)
        << "present: the Update may clear its alias";
    // The SDK's implicit usings are items too: an Update reaches them.
    CSharpProjects p;
    EXPECT_TRUE(p.set("A/A.csproj",
                      sdk("<PropertyGroup><ImplicitUsings>enable</ImplicitUsings></PropertyGroup>"
                          "<ItemGroup><Using Update=\"System.IO\" Alias=\"S\" /></ItemGroup>")));
    EXPECT_EQ(p.scope("A/App.cs", "System.IO", {}), Tri::maybe);
    // A ProjectReference that was never included is not turned into a reference.
    CSharpProjects r;
    EXPECT_TRUE(r.set("Lib/Lib.csproj", sdk("")));
    EXPECT_TRUE(r.set("A/A.csproj", sdk("<ItemGroup><ProjectReference Update=\"../Lib/Lib.csproj\" "
                                        "ReferenceOutputAssembly=\"true\" /></ItemGroup>")));
    EXPECT_EQ(r.visible("A/App.cs", "Lib/X.cs", false), Tri::maybe) << "never a reference";
}

TEST(CSharpProjectUpdates, AnUpdateThatMayMakeAUsingStaticIsNotModelled) {
    // `global using static Ext.C;`: C's extensions are in scope, C is in Ext.
    EXPECT_EQ(
        scope_of("<Using Include=\"Ext.C\" /><Using Update=\"Ext.C\" Static=\"true\" />", "Ext"),
        Tri::maybe);
    EXPECT_EQ(
        scope_of("<Using Include=\"Ext.C\" /><Using Update=\"Ext.C\" Static=\"$(S)\" />", "Ext"),
        Tri::maybe);
    EXPECT_EQ(scope_of("<Using Include=\"Ext.C\" />"
                       "<Using Update=\"Ext.C\"><Static Condition=\"'$(X)'=='1'\">true</Static>"
                       "</Using>",
                       "Ext"),
              Tri::maybe);
    EXPECT_EQ(scope_of("<Using Update=\"Ext.C\" Static=\"true\" />", "Ext"), Tri::no)
        << "of no item: nothing";
    EXPECT_EQ(
        scope_of("<Using Include=\"Ext.C\" /><Using Update=\"Ext.C\" Static=\"false\" />", "Ext"),
        Tri::no)
        << "not static: still only Ext.C";
    // An Include's static metadata, however written.
    EXPECT_EQ(scope_of("<Using Include=\"Ext.C\" Static=\"True\" />", "Ext"), Tri::maybe);
    EXPECT_EQ(scope_of("<Using Include=\"Ext.C\" Static=\"$(S)\" />", "Ext"), Tri::maybe);
    EXPECT_EQ(scope_of("<Using Include=\"Ext.C\" Alias=\"\" Static=\"true\" />", "Ext"),
              Tri::maybe);
    EXPECT_EQ(scope_of("<Using Include=\"Ext.C\"><Static Condition=\"'$(X)'=='1'\">true</Static>"
                       "</Using>",
                       "Ext"),
              Tri::maybe);
    // A static item definition is a default for every Using item.
    CSharpProjects d;
    EXPECT_TRUE(
        d.set("A/A.csproj", sdk("<ItemDefinitionGroup><Using><Static>true</Static></Using>"
                                "</ItemDefinitionGroup><ItemGroup><Using Include=\"Ext.C\" />"
                                "</ItemGroup>")));
    EXPECT_EQ(d.scope("A/App.cs", "Ext", {}), Tri::maybe);
    // A target's Update is not evaluated: it may make any item static.
    CSharpProjects t;
    EXPECT_TRUE(t.set("A/A.csproj",
                      sdk("<ItemGroup><Using Include=\"Ext.C\" /></ItemGroup><Target Name=\"T\">"
                          "<ItemGroup><Using Update=\"Ext.C\" Static=\"true\" /></ItemGroup>"
                          "</Target>")));
    EXPECT_EQ(t.scope("A/App.cs", "Ext", {}), Tri::maybe);
}

TEST(CSharpProjectUpdates, ARemoveActsOnTheItemOfItsValueNotOnScope) {
    // `global using static Ext.C;` (or Ext.Tools) survives `<Using Remove="Ext" />`:
    // the removal names the item Ext, not what Ext.C's extensions put in scope.
    EXPECT_EQ(
        scope_of("<Using Include=\"Ext.C\" Static=\"true\" /><Using Remove=\"Ext\" />", "Ext"),
        Tri::maybe);
    EXPECT_EQ(
        scope_of("<Using Include=\"Ext.Tools\" Static=\"true\" /><Using Remove=\"Ext\" />", "Ext"),
        Tri::maybe);
    EXPECT_EQ(scope_of("<Using Include=\"Ext.C\" /><Using Update=\"Ext.C\" Static=\"true\" />"
                       "<Using Remove=\"Ext\" />",
                       "Ext"),
              Tri::maybe);
    EXPECT_EQ(scope_of("<Using Include=\"Ext.C;Ext\" Exclude=\"Ext\" Static=\"true\" />", "Ext"),
              Tri::maybe)
        << "an exclusion takes out the value Ext only";
    EXPECT_EQ(
        scope_of("<Using Include=\"Ext.C\" Static=\"true\" /><Using Remove=\"Ext.C\" />", "Ext"),
        Tri::no)
        << "the static item itself removed";
}

TEST(CSharpProjectUpdates, AnUpdateValueMustItselfNameAnItemThatExists) {
    // `Other` exists, `Ext` does not: the update of `Ext;Other` creates no Ext.
    EXPECT_EQ(
        scope_of("<Using Include=\"Other\" /><Using Update=\"Ext;Other\" Alias=\"\" />", "Ext"),
        Tri::no);
    EXPECT_EQ(
        scope_of("<Using Include=\"Other\" /><Using Update=\"Ext;Other\" Alias=\"\" />", "Other"),
        Tri::yes)
        << "Other stays a plain using";
    CSharpProjects r;
    EXPECT_TRUE(r.set("Lib/Lib.csproj", sdk("")));
    EXPECT_TRUE(r.set("Other/Other.csproj", sdk("")));
    EXPECT_TRUE(r.set("A/A.csproj",
                      sdk("<ItemGroup><ProjectReference Include=\"../Other/Other.csproj\" />"
                          "<ProjectReference Update=\"../Lib/Lib.csproj;../Other/Other.csproj\" "
                          "ReferenceOutputAssembly=\"true\" /></ItemGroup>")));
    EXPECT_EQ(r.visible("A/App.cs", "Lib/X.cs", false), Tri::maybe) << "Lib never referenced";
    EXPECT_EQ(r.visible("A/App.cs", "Other/X.cs", false), Tri::yes);
}

// N items each updated by a literal Update of its own value: an update finds the items
// of its value by index, never by scanning the ones before it (N*N). Measured in CPU time.
TEST(CSharpProjectUpdates, AnUpdateFindsItsItemsByValue) {
    const auto cpu_seconds = [](int items) {
        std::string body;
        for (int i = 0; i < items; ++i) {
            const auto n = "N" + std::to_string(i);
            body += "<Using Include=\"" + n + "\" Alias=\"A\" /><Using Update=\"" + n +
                    "\" Alias=\"\" />";
        }
        CSharpProjects p;
        EXPECT_TRUE(p.set("A/A.csproj", sdk("<ItemGroup>" + body + "</ItemGroup>")));
        EXPECT_EQ(p.scope("A/App.cs", "N0", {}), Tri::maybe); // links
        return ulsp::test::cpu_seconds_per_call(
            [&] { EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::no); });
    };
    const double few = cpu_seconds(1000);
    const double many = cpu_seconds(8000);
    // Linear, 8x the items cost 8x; scanning the items before each update measured 64x.
    EXPECT_LE(many, 16 * few) << "8000 items cost " << many << " s of CPU, 1000 cost " << few
                              << " s";
}

// N spellings of one value that differ in case, then N removes of it: a remove reaches the
// other spellings as `maybe`, noted once for all of them, never one by one (N*N).
TEST(CSharpProjectUpdates, ARemoveReachesTheOtherSpellingsOfItsValueAtOnce) {
    const auto cpu_seconds = [](unsigned items) {
        std::string body;
        for (unsigned i = 0; i < items; ++i) {
            std::string spelling = "abcdefghijklm"; // 2^13 spellings
            for (unsigned bit = 0; bit < spelling.size(); ++bit) {
                if (((i >> bit) & 1U) != 0) {
                    spelling[bit] = static_cast<char>(spelling[bit] - 'a' + 'A');
                }
            }
            body += "<Using Include=\"" + spelling + "\" />";
        }
        for (unsigned i = 0; i < items; ++i) {
            body += "<Using Remove=\"abcdefghijklm\" />";
        }
        CSharpProjects p;
        EXPECT_TRUE(p.set("A/A.csproj", sdk("<ItemGroup>" + body + "</ItemGroup>")));
        EXPECT_EQ(p.scope("A/App.cs", "Abcdefghijklm", {}), Tri::maybe); // links
        EXPECT_EQ(p.scope("A/App.cs", "abcdefghijklm", {}), Tri::no);
        return ulsp::test::cpu_seconds_per_call(
            [&] { EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::no); });
    };
    const double few = cpu_seconds(1000);
    const double many = cpu_seconds(8000);
    // Linear, 8x the items cost 8x; visiting every spelling on each remove costs 64x.
    EXPECT_LE(many, 16 * few) << "8000 spellings cost " << many << " s of CPU, 1000 cost " << few
                              << " s";
}

// N projects each reference `../Shared/*.csproj`, a folder of one project: the glob's
// fixed directory narrows the projects it is matched against, so linking is linear, not
// N*N. Measured in CPU time.
TEST(CSharpProjectUpdates, AGlobReferenceIsMatchedOnlyUnderItsFixedDirectory) {
    // Setting the projects and the first question, which links them: both linear when
    // linking is, so the unit repeated is the whole of it.
    const auto cpu_seconds = [](int projects) {
        return ulsp::test::cpu_seconds_per_call([projects] {
            CSharpProjects p;
            EXPECT_TRUE(p.set("Shared/Lib.csproj", sdk("")));
            for (int i = 0; i < projects; ++i) {
                const auto n = "P" + std::to_string(i);
                EXPECT_TRUE(p.set(n + "/" + n + ".csproj",
                                  sdk("<ItemGroup><Compile Include=\"../Common/Caller.cs\" />"
                                      "<ProjectReference Include=\"../Shared/*.csproj\" />"
                                      "</ItemGroup>")));
            }
            EXPECT_EQ(p.visible("Common/Caller.cs", "Shared/X.cs", false), Tri::yes); // links
        });
    };
    const double few = cpu_seconds(100);
    const double many = cpu_seconds(800);
    // Linear, 8x the projects cost 8x; matching every project measured 64x.
    EXPECT_LE(many, 16 * few) << "800 projects cost " << many << " s of CPU, 100 cost " << few
                              << " s";
    // What the narrowing must keep: a nested folder under `**`, a glob in the folder.
    CSharpProjects g;
    EXPECT_TRUE(g.set("Shared/Deep/Lib.csproj", sdk("")));
    EXPECT_TRUE(g.set("Lib2/Lib2.csproj", sdk("")));
    EXPECT_TRUE(
        g.set("A/A.csproj", sdk("<ItemGroup><ProjectReference Include=\"../Shared/**/*.csproj;"
                                "../Lib?/*.csproj\" /></ItemGroup>")));
    EXPECT_EQ(g.visible("A/App.cs", "Shared/Deep/X.cs", false), Tri::yes);
    EXPECT_EQ(g.visible("A/App.cs", "Lib2/X.cs", false), Tri::yes);
    EXPECT_EQ(g.visible("A/App.cs", "Other/X.cs", false), Tri::maybe);
}

} // namespace
