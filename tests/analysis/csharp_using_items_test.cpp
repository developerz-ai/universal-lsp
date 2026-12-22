// The Using items of a C# project against MSBuild's semantics, case by case: an
// Include, Update or Remove acts on the items of its own value (each value of a `;`
// list separately, an Update only on items that exist); only the items left then put
// a namespace in scope — a plain one its own, a static one (`global using static
// N.C;`) perhaps any. Every combination of operation, metadata (plain, static, alias,
// conditional, computed) and value (the same, a prefix, a list, another case), across
// Directory.Build.props, the project and Directory.Build.targets. A `maybe` marks
// what is not modelled; a certain answer must be MSBuild's.
#include "../../analysis/src/resolve/csharp_projects.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis::resolve;

struct Case {
    std::string_view why;
    std::string project; // the body of an SDK project
    std::string_view space;
    Tri want;
    std::string props = {};   // the body of Directory.Build.props
    std::string targets = {}; // the body of Directory.Build.targets
};

std::string items(std::string_view body) {
    return "<ItemGroup>" + std::string(body) + "</ItemGroup>";
}

constexpr Tri kYes = Tri::yes;
constexpr Tri kNo = Tri::no;
constexpr Tri kMaybe = Tri::maybe;

// clang-format off
const Case kCases[] = {
    // Include and Remove, plain, by value.
    {"an include", items(R"x(<Using Include="Ext" />)x"), "Ext", kYes},
    {"removed", items(R"x(<Using Include="Ext" /><Using Remove="Ext" />)x"), "Ext", kNo},
    {"removed in another case: Windows matches it", items(R"x(<Using Include="Ext" /><Using Remove="ext" />)x"), "Ext", kMaybe},
    {"a remove of a longer value", items(R"x(<Using Include="Ext" /><Using Remove="Ext.C" />)x"), "Ext", kYes},
    {"a remove of a prefix", items(R"x(<Using Include="Ext.C" /><Using Remove="Ext" />)x"), "Ext.C", kYes},
    {"a plain Ext.C is not Ext", items(R"x(<Using Include="Ext.C" />)x"), "Ext", kNo},
    {"one value of a list removed", items(R"x(<Using Include="Ext;Other" /><Using Remove="Other" />)x"), "Ext", kYes},
    {"the other value of a list removed", items(R"x(<Using Include="Ext;Other" /><Using Remove="Other" />)x"), "Other", kNo},
    {"every value removed", items(R"x(<Using Include="Ext;Other" /><Using Remove="Other;Ext" />)x"), "Ext", kNo},
    {"a value twice, removed", items(R"x(<Using Include="Ext;Ext" /><Using Remove="Ext" />)x"), "Ext", kNo},
    {"excluded", items(R"x(<Using Include="Ext;Other" Exclude="Ext" />)x"), "Ext", kNo},
    {"not excluded", items(R"x(<Using Include="Ext;Other" Exclude="Ext" />)x"), "Other", kYes},
    {"excluded in another case", items(R"x(<Using Include="Ext" Exclude="ext" />)x"), "Ext", kMaybe},
    {"excluded by a glob", items(R"x(<Using Include="Ext" Exclude="E*" />)x"), "Ext", kMaybe},
    {"removed before it is included", items(R"x(<Using Remove="Ext" /><Using Include="Ext" />)x"), "Ext", kYes},
    {"another case is another namespace", items(R"x(<Using Include="ext" />)x"), "Ext", kNo},
    {"both cases imported: Ext is certain", items(R"x(<Using Include="Ext;ext" />)x"), "Ext", kYes},
    {"both cases imported: ext is certain", items(R"x(<Using Include="Ext;ext" />)x"), "ext", kYes},
    {"both cases, in two items", items(R"x(<Using Include="Ext" /><Using Include="ext" />)x"), "Ext", kYes},
    {"both cases, the other one removed: Windows may remove this one too", items(R"x(<Using Include="Ext;ext" /><Using Remove="ext" />)x"), "Ext", kMaybe},
    {"both cases, the other one removed: it is gone", items(R"x(<Using Include="Ext;ext" /><Using Remove="ext" />)x"), "ext", kNo},
    {"both cases, this one removed: the other may be too", items(R"x(<Using Include="Ext;ext" /><Using Remove="Ext" />)x"), "ext", kMaybe},
    {"the other case removed before this one is included", items(R"x(<Using Include="ext" /><Using Remove="ext" /><Using Include="Ext" />)x"), "Ext", kYes},
    {"both cases, the other one removed, this one included again", items(R"x(<Using Include="Ext;ext" /><Using Remove="ext" /><Using Include="Ext" />)x"), "Ext", kYes},
    {"both cases, a third one removed", items(R"x(<Using Include="Ext;ext" /><Using Remove="EXT" />)x"), "ext", kMaybe},
    {"both cases, the other one aliased: Windows may alias this one too", items(R"x(<Using Include="Ext;ext" /><Using Update="ext" Alias="E" />)x"), "Ext", kMaybe},
    {"both cases, the other one left plain", items(R"x(<Using Include="Ext;ext" /><Using Update="ext" Alias="" />)x"), "Ext", kYes},
    {"global:: names the namespace", items(R"x(<Using Include="global::Ext" />)x"), "Ext", kYes},
    {"global::Ext is another item than Ext", items(R"x(<Using Include="global::Ext" /><Using Remove="Ext" />)x"), "Ext", kYes},
    {"a conditional include", items(R"x(<Using Include="Ext" Condition="'$(X)'=='1'" />)x"), "Ext", kMaybe},
    {"a conditional remove", items(R"x(<Using Include="Ext" /><Using Remove="Ext" Condition="'$(X)'=='1'" />)x"), "Ext", kMaybe},
    {"a certain include, a conditional one, a remove", items(R"x(<Using Include="Ext" /><Using Include="Ext" Condition="'$(X)'=='1'" /><Using Remove="Ext" />)x"), "Ext", kNo},
    {"a computed include may be any value", items(R"x(<Using Include="$(X)" />)x"), "Ext", kMaybe},
    {"a computed include, then a remove", items(R"x(<Using Include="$(X)" /><Using Remove="Ext" />)x"), "Ext", kMaybe},
    {"a computed remove", items(R"x(<Using Include="Ext" /><Using Remove="$(X)" />)x"), "Ext", kMaybe},
    {"a glob include is a file glob", items(R"x(<Using Include="Ex*" />)x"), "Ext", kMaybe},
    {"a glob remove", items(R"x(<Using Include="Ext" /><Using Remove="Ex*" />)x"), "Ext", kMaybe},
    // Alias.
    {"an alias brings no namespace", items(R"x(<Using Include="Ext" Alias="E" />)x"), "Ext", kNo},
    {"an alias and a plain item of one value", items(R"x(<Using Include="Ext" Alias="E" /><Using Include="Ext" />)x"), "Ext", kYes},
    {"an alias, conditional", items(R"x(<Using Include="Ext"><Alias Condition="'$(X)'=='1'">E</Alias></Using>)x"), "Ext", kMaybe},
    {"an alias, computed", items(R"x(<Using Include="Ext" Alias="$(A)" />)x"), "Ext", kMaybe},
    {"an empty alias is none", items(R"x(<Using Include="Ext" Alias="" />)x"), "Ext", kYes},
    // Update: of the items of its own value that exist.
    {"an update clearing an alias", items(R"x(<Using Include="Ext" Alias="E" /><Using Update="Ext" Alias="" />)x"), "Ext", kMaybe},
    {"an update setting an alias", items(R"x(<Using Include="Ext" /><Using Update="Ext" Alias="E" />)x"), "Ext", kMaybe},
    {"an update that leaves a plain using plain", items(R"x(<Using Include="Ext" /><Using Update="Ext" Alias="" />)x"), "Ext", kYes},
    {"an update of another value", items(R"x(<Using Include="Ext" /><Using Update="Other" Alias="E" />)x"), "Ext", kYes},
    {"an update of a prefix", items(R"x(<Using Include="Ext.C" Alias="E" /><Using Update="Ext" Alias="" />)x"), "Ext.C", kNo},
    {"an update of a value of no item", items(R"x(<Using Include="Other" /><Using Update="Ext;Other" Alias="" />)x"), "Ext", kNo},
    {"an update of a list reaches each value", items(R"x(<Using Include="Ext" Alias="E" /><Using Include="Other" /><Using Update="Other;Ext" Alias="" />)x"), "Ext", kMaybe},
    {"an update before the include", items(R"x(<Using Update="Ext" Alias="" /><Using Include="Ext" Alias="E" />)x"), "Ext", kNo},
    {"an update of a removed item", items(R"x(<Using Include="Ext" Alias="E" /><Using Remove="Ext" /><Using Update="Ext" Alias="" />)x"), "Ext", kNo},
    {"an update in another case", items(R"x(<Using Include="Ext" Alias="E" /><Using Update="ext" Alias="" />)x"), "Ext", kMaybe},
    {"a computed update setting an alias", items(R"x(<Using Include="Ext" /><Using Update="$(X)" Alias="E" />)x"), "Ext", kMaybe},
    {"a computed update clearing an alias", items(R"x(<Using Include="Ext" Alias="E" /><Using Update="$(X)" Alias="" />)x"), "Ext", kMaybe},
    {"a computed update that leaves a plain using plain", items(R"x(<Using Include="Ext" /><Using Update="$(X)" Alias="" />)x"), "Ext", kYes},
    {"an aliased item of a computed value, cleared", items(R"x(<Using Include="$(X)" Alias="E" /><Using Update="Ext" Alias="" />)x"), "Ext", kMaybe},
    {"an aliased item of a computed value, made static", items(R"x(<Using Include="$(X)" Alias="E" /><Using Update="Ext.C" Static="true" />)x"), "Other", kMaybe},
    {"an aliased item of a computed value", items(R"x(<Using Include="$(X)" Alias="E" />)x"), "Ext", kNo},
    {"a computed update creates no item", items(R"x(<Using Update="$(X)" Alias="" />)x"), "Ext", kNo},
    // Static: C's extensions, of any namespace, while the item is left.
    {"a static include", items(R"x(<Using Include="Ext.C" Static="true" />)x"), "Ext", kMaybe},
    {"a static include, any namespace", items(R"x(<Using Include="Ext.C" Static="true" />)x"), "Other", kMaybe},
    {"a static include, a prefix removed", items(R"x(<Using Include="Ext.C" Static="true" /><Using Remove="Ext" />)x"), "Ext", kMaybe},
    {"a static Ext.Tools, Ext removed", items(R"x(<Using Include="Ext.Tools" Static="true" /><Using Remove="Ext" />)x"), "Ext", kMaybe},
    {"a static include removed", items(R"x(<Using Include="Ext.C" Static="true" /><Using Remove="Ext.C" />)x"), "Ext", kNo},
    {"a static include excluded", items(R"x(<Using Include="Ext.C" Exclude="Ext.C" Static="true" />)x"), "Ext", kNo},
    {"a static list, one value removed", items(R"x(<Using Include="Ext.C;Other" Static="true" /><Using Remove="Other" />)x"), "Ext", kMaybe},
    {"a static list, every value removed", items(R"x(<Using Include="Ext.C;Other" Static="true" /><Using Remove="Ext.C;Other" />)x"), "Ext", kNo},
    {"static and an alias: which the SDK writes is not modelled", items(R"x(<Using Include="Ext.C" Alias="E" Static="true" />)x"), "Ext", kMaybe},
    {"static, computed", items(R"x(<Using Include="Ext.C" Static="$(S)" />)x"), "Ext", kMaybe},
    {"static, computed, removed", items(R"x(<Using Include="Ext.C" Static="$(S)" /><Using Remove="Ext.C" />)x"), "Ext", kNo},
    {"static, conditional", items(R"x(<Using Include="Ext.C"><Static Condition="'$(X)'=='1'">true</Static></Using>)x"), "Ext", kMaybe},
    {"static false is plain", items(R"x(<Using Include="Ext.C" Static="false" />)x"), "Ext", kNo},
    {"an update making it static", items(R"x(<Using Include="Ext.C" /><Using Update="Ext.C" Static="true" />)x"), "Other", kMaybe},
    {"an update making it static, a prefix removed", items(R"x(<Using Include="Ext.C" /><Using Update="Ext.C" Static="true" /><Using Remove="Ext" />)x"), "Ext", kMaybe},
    {"an update making static no item", items(R"x(<Using Update="Ext.C" Static="true" />)x"), "Ext", kNo},
    {"an update making static a removed item", items(R"x(<Using Include="Ext.C" /><Using Remove="Ext.C" /><Using Update="Ext.C" Static="true" />)x"), "Ext", kNo},
    {"an update making static another value's item", items(R"x(<Using Include="Ext.C" /><Using Update="Ext.D" Static="true" />)x"), "Ext", kNo},
    {"a computed update may make any item static", items(R"x(<Using Include="Other" /><Using Update="$(X)" Static="true" />)x"), "Ext", kMaybe},
    {"a static update of no items at all", items(R"x(<Using Update="$(X)" Static="true" />)x"), "Ext", kNo},
    // Item definitions: a default for every item, wherever written.
    {"a static definition", R"x(<ItemDefinitionGroup><Using><Static>true</Static></Using></ItemDefinitionGroup>)x" "<ItemGroup><Using Include=\"Ext.C\" /></ItemGroup>", "Other", kMaybe},
    {"an alias definition", R"x(<ItemDefinitionGroup><Using><Alias>X</Alias></Using></ItemDefinitionGroup>)x" "<ItemGroup><Using Include=\"Ext\" /></ItemGroup>", "Ext", kMaybe},
    {"an alias definition after the item", R"x(<ItemGroup><Using Include="Ext" /></ItemGroup><ItemDefinitionGroup><Using><Alias>X</Alias></Using></ItemDefinitionGroup>)x", "Ext", kMaybe},
    {"a definition of no item", R"x(<ItemDefinitionGroup><Using><Static>true</Static></Using></ItemDefinitionGroup>)x", "Ext", kNo},
    // Across documents: Directory.Build.props, the project, Directory.Build.targets.
    {"included in props, removed in the project", items(R"x(<Using Remove="Ext" />)x"), "Ext", kNo, items(R"x(<Using Include="Ext" />)x")},
    {"removed in the project, included in targets", items(R"x(<Using Remove="Ext" />)x"), "Ext", kYes, {}, items(R"x(<Using Include="Ext" />)x")},
    {"removed in targets", items(R"x(<Using Include="Ext" />)x"), "Ext", kNo, {}, items(R"x(<Using Remove="Ext" />)x")},
    {"aliased in props, cleared in the project", items(R"x(<Using Update="Ext" Alias="" />)x"), "Ext", kMaybe, items(R"x(<Using Include="Ext" Alias="E" />)x")},
    {"an update in the project before the include in targets", items(R"x(<Using Update="Ext" Alias="" />)x"), "Ext", kNo, {}, items(R"x(<Using Include="Ext" Alias="E" />)x")},
    {"static in props, a prefix removed in targets", "", "Ext", kMaybe, items(R"x(<Using Include="Ext.C" Static="true" />)x"), items(R"x(<Using Remove="Ext" />)x")},
    {"a target's remove runs after targets' include", R"x(<Target Name="T"><ItemGroup><Using Remove="Ext" /></ItemGroup></Target>)x", "Ext", kMaybe, {}, items(R"x(<Using Include="Ext" />)x")},
    {"a definition in props reaches the project's items", items(R"x(<Using Include="Ext" />)x"), "Ext", kMaybe, R"x(<ItemDefinitionGroup><Using><Alias>X</Alias></Using></ItemDefinitionGroup>)x"},
    // The SDK's implicit usings are items, added after Directory.Build.props.
    {"an implicit using", "<PropertyGroup><ImplicitUsings>enable</ImplicitUsings></PropertyGroup>", "System.IO", kYes},
    {"an implicit using removed", "<PropertyGroup><ImplicitUsings>enable</ImplicitUsings></PropertyGroup>" "<ItemGroup><Using Remove=\"System.IO\" /></ItemGroup>", "System.IO", kNo},
    {"an implicit using aliased", "<PropertyGroup><ImplicitUsings>enable</ImplicitUsings></PropertyGroup>" "<ItemGroup><Using Update=\"System.IO\" Alias=\"S\" /></ItemGroup>", "System.IO", kMaybe},
    {"an implicit using made static", "<PropertyGroup><ImplicitUsings>enable</ImplicitUsings></PropertyGroup>" "<ItemGroup><Using Update=\"System.IO\" Static=\"true\" /></ItemGroup>", "Ext", kMaybe},
    {"another implicit using removed", "<PropertyGroup><ImplicitUsings>enable</ImplicitUsings></PropertyGroup>" "<ItemGroup><Using Remove=\"System\" /></ItemGroup>", "System.IO", kYes},
    {"implicit usings computed", "<PropertyGroup><ImplicitUsings>$(X)</ImplicitUsings></PropertyGroup>", "System.IO", kMaybe},
};
// clang-format on

TEST(CSharpUsingItems, EachCaseAsMSBuildFoldsIt) {
    for (const auto& c : kCases) {
        CSharpProjects p;
        if (!c.props.empty()) {
            EXPECT_TRUE(p.set("Directory.Build.props", "<Project>" + c.props + "</Project>"));
        }
        if (!c.targets.empty()) {
            EXPECT_TRUE(p.set("Directory.Build.targets", "<Project>" + c.targets + "</Project>"));
        }
        EXPECT_TRUE(
            p.set("A/A.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\">" + c.project + "</Project>"));
        EXPECT_EQ(p.scope("A/App.cs", c.space, {}), c.want) << c.why;
    }
}

} // namespace
