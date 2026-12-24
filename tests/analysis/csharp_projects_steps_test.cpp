// What reading C# projects costs as a workspace grows, in steps (steps.hpp): in line with the
// projects and items in it, never with their square.
#include "../../analysis/src/resolve/csharp_projects.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis::resolve;
using ulsp::test::growth;
using ulsp::test::linear;
using ulsp::test::steps_of;

std::string sdk(const std::string& body) {
    return "<Project Sdk=\"Microsoft.NET.Sdk\">\n" + body + "\n</Project>\n";
}

// Whether a compilation sees another project's declaration is asked of the project's references,
// indexed by path: the work does not grow with the projects that are not referenced. N projects
// compile one linked file and reference the same library, the last project in order.
TEST(CSharpProjectSteps, SeeingThroughAReferenceDoesNotScanEveryProject) {
    const auto cost = [](int projects) {
        CSharpProjects p;
        EXPECT_TRUE(p.set("Z/Lib.csproj", sdk("")));
        for (int i = 0; i < projects; ++i) {
            const auto n = "P" + std::to_string(i);
            EXPECT_TRUE(p.set(n + "/" + n + ".csproj",
                              sdk("<ItemGroup><Compile Include=\"../Shared/Caller.cs\" />"
                                  "<ProjectReference Include=\"../Z/Lib.csproj\" />"
                                  "</ItemGroup>")));
        }
        // The first question links the projects, which must not scan them either.
        return steps_of(
            [&] { EXPECT_EQ(p.visible("Shared/Caller.cs", "Z/X.cs", false), Tri::yes); });
    };
    EXPECT_LE(growth(cost, 50), linear);
}

// N items each updated by a literal Update of its own value: an update finds the items of its
// value by index, never by scanning the ones before it.
TEST(CSharpProjectSteps, AnUpdateFindsItsItemsByValue) {
    const auto cost = [](int items) {
        std::string body;
        for (int i = 0; i < items; ++i) {
            const auto n = "N" + std::to_string(i);
            body += "<Using Include=\"" + n + "\" Alias=\"A\" /><Using Update=\"" + n +
                    "\" Alias=\"\" />";
        }
        CSharpProjects p;
        EXPECT_TRUE(p.set("A/A.csproj", sdk("<ItemGroup>" + body + "</ItemGroup>")));
        return steps_of([&] { EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::no); });
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// N spellings of one value that differ in case, then N removes of it: a remove reaches the other
// spellings as `maybe`, noted once for all of them, never one by one.
TEST(CSharpProjectSteps, ARemoveReachesTheOtherSpellingsOfItsValueAtOnce) {
    const auto cost = [](int items) {
        std::string body;
        for (int i = 0; i < items; ++i) {
            std::string spelling = "abcdefghijklm"; // 2^13 spellings
            for (unsigned bit = 0; bit < spelling.size(); ++bit) {
                if (((static_cast<unsigned>(i) >> bit) & 1U) != 0) {
                    spelling[bit] = static_cast<char>(spelling[bit] - 'a' + 'A');
                }
            }
            body += "<Using Include=\"" + spelling + "\" />";
        }
        for (int i = 0; i < items; ++i) {
            body += "<Using Remove=\"abcdefghijklm\" />";
        }
        CSharpProjects p;
        EXPECT_TRUE(p.set("A/A.csproj", sdk("<ItemGroup>" + body + "</ItemGroup>")));
        EXPECT_EQ(p.scope("A/App.cs", "Abcdefghijklm", {}), Tri::maybe);
        EXPECT_EQ(p.scope("A/App.cs", "abcdefghijklm", {}), Tri::no);
        return steps_of([&] { EXPECT_EQ(p.scope("A/App.cs", "Ext", {}), Tri::no); });
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// N projects each reference `../Shared/*.csproj`, a folder of one project: the glob's fixed
// directory narrows the projects it is matched against.
TEST(CSharpProjectSteps, AGlobReferenceIsMatchedOnlyUnderItsFixedDirectory) {
    const auto cost = [](int projects) {
        CSharpProjects p;
        EXPECT_TRUE(p.set("Shared/Lib.csproj", sdk("")));
        for (int i = 0; i < projects; ++i) {
            const auto n = "P" + std::to_string(i);
            EXPECT_TRUE(p.set(n + "/" + n + ".csproj",
                              sdk("<ItemGroup><Compile Include=\"../Common/Caller.cs\" />"
                                  "<ProjectReference Include=\"../Shared/*.csproj\" />"
                                  "</ItemGroup>")));
        }
        return steps_of(
            [&] { EXPECT_EQ(p.visible("Common/Caller.cs", "Shared/X.cs", false), Tri::yes); });
    };
    EXPECT_LE(growth(cost, 50), linear);
}

} // namespace
