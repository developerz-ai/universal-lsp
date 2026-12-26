// Which of the types of one name a C# file means, by how near their projects are to its own
// (resolve/csharp_kin.cpp): what another project declares is seen through a reference, and what
// it declares in the global namespace, through nothing else.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// The edges out of what is in `from`, to any file but its own.
std::string out_of(const std::string& from, const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.starts_with(from + ":") && line.find("-> " + from) == std::string::npos) {
            out += line.substr(from.size() + 1) + "\n";
        }
    }
    return out;
}

std::string project(const std::string& items = {}) {
    return "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>" + items + "</ItemGroup></Project>\n";
}

std::string reference(const std::string& path) {
    return R"(<ProjectReference Include=")" + path + R"(" />)";
}

const std::string kLoose = "public static class Constants { public const int Max = 1; }\n";
const std::string kOurs = "namespace Shop.Infrastructure;\ninternal static class Constants { "
                          "public const int Max = 128; }\n";
const std::string kParser = "using Shop.Infrastructure;\nnamespace Shop.Http;\n"
                            "class Parser { int Size() => Constants.Max; }\n";

std::string size_reads(const std::string& target) {
    return "Shop.Http.Parser.Size -reads[resolved]-> " + target + ".Max\n" +
           "Shop.Http.Parser.Size -references[resolved]-> " + target + "\n";
}

// aspnetcore: a trimming test's global `Constants` had what Kestrel says of its own.
TEST(CSharpKin, AUsingIsMeantBeforeTheGlobalNamespaceOfAnotherProject) {
    EXPECT_EQ(out_of("kestrel/Parser.cs", {{"trim/trim.csproj", project()},
                                           {"trim/Constants.cs", kLoose},
                                           {"kestrel/kestrel.csproj", project()},
                                           {"kestrel/Constants.cs", kOurs},
                                           {"kestrel/Parser.cs", kParser}}),
              size_reads("kestrel/Constants.cs:Shop.Infrastructure.Constants"));
}

TEST(CSharpKin, TheGlobalNamespaceOfAProjectReferencedIsNearerThanAUsing) {
    // Every way to name it, and through another project.
    Files files{{"src/trim/trim.csproj", project()},
                {"src/trim/Constants.cs", kLoose},
                {"src/mid/mid.csproj", project(reference(R"(..\trim\trim.csproj)"))},
                {"src/infra/infra.csproj", project()},
                {"src/infra/Constants.cs", kOurs},
                {"src/kestrel/Parser.cs", kParser}};
    for (const std::string& to :
         {reference(R"(..\trim\trim.csproj)"), reference(R"($(RepoRoot)src\trim\trim.csproj)"),
          reference(R"($(MSBuildThisFileDirectory)..\trim\trim.csproj)"),
          reference(R"(..\mid\mid.csproj)"), reference(R"(..\Trim\Trim.csproj)"),
          std::string(R"(<PackageReference Include="trim" Version="1.0.0" />)"),
          std::string(R"(<Reference Include="trim, Version=1.0.0.0" />)")}) {
        files["src/kestrel/kestrel.csproj"] = project(to);
        EXPECT_EQ(out_of("src/kestrel/Parser.cs", files),
                  size_reads("src/trim/Constants.cs:Constants"))
            << to;
    }
}

const std::string kStore = "using Microsoft.EntityFrameworkCore;\nnamespace Shop;\n"
                           "public class Store(DbContext db) { void Save() => db.SaveChanges(); }\n"
                           "public class Mine : DbContext { void Flush() => SaveChanges(); }\n";
const std::string kSample = "public class DbContext { public void SaveChanges() { } }\n";

// aspnetcore: a sample's `DbContext` had 97 uses of Entity Framework's.
TEST(CSharpKin, NothingIsMeantThatNoReferenceLeadsTo) {
    const Files files{{"sample/sample.csproj", project()},
                      {"sample/DbContext.cs", kSample},
                      {"store/store.csproj",
                       project(R"(<PackageReference Include="Microsoft.EntityFrameworkCore" />)")},
                      {"store/Store.cs", kStore}};
    EXPECT_EQ(out_of("store/Store.cs", files).find("DbContext\n"), std::string::npos)
        << out_of("store/Store.cs", files);
    EXPECT_EQ(out_of("store/Store.cs", files).find("[resolved]"), std::string::npos)
        << out_of("store/Store.cs", files);
}

TEST(CSharpKin, WhatMayLeadThereMakesItAGuess) {
    // The project imports a file, which is not read.
    const std::string imports = "<Project Sdk=\"Microsoft.NET.Sdk\">"
                                "<Import Project=\"..\\common.props\" /></Project>\n";
    const auto found = out_of("store/Store.cs", {{"sample/sample.csproj", project()},
                                                 {"sample/DbContext.cs", kSample},
                                                 {"store/store.csproj", imports},
                                                 {"store/Store.cs", kStore}});
    EXPECT_NE(found.find("Shop.Mine -extends_candidate[heuristic of 1]-> "
                         "sample/DbContext.cs:DbContext\n"),
              std::string::npos)
        << found;
}

TEST(CSharpKin, WithoutProjectsEveryFileIsOfOneProgram) {
    const auto found = out_of("store/Store.cs", {{"sample/DbContext.cs", kSample},
                                                 {"store/Store.cs", kStore},
                                                 {"tool/t.csproj", project()}});
    EXPECT_NE(found.find("Shop.Mine -extends[resolved]-> sample/DbContext.cs:DbContext\n"),
              std::string::npos)
        << found;
}

// aspnetcore: `app.Run(args)` of a tool's tests went to a private `Run` of a third `Program`.
TEST(CSharpKin, OfTwoTypesWithOneFullNameTheOneOfTheProjectReferenced) {
    const std::string tests =
        "namespace Shop.Tool.Tests;\npublic class ProgramTests {\n"
        "  public void Runs() { var app = new Program(); app.Run([\"a\"]); }\n}\n";
    Files files{
        {"tool/tool.csproj", project()},
        {"tool/Program.cs",
         "namespace Shop.Tool;\n"
         "internal abstract class ProgramBase { internal int Run(string[] a) => 0; }\n"
         "internal sealed class Program : ProgramBase { }\n"},
        {"exe/exe.csproj", project()},
        {"exe/Program.cs", "namespace Shop.Tool;\n"
                           "internal sealed class Program { private static int Main() => 0; }\n"},
        {"stress/stress.csproj", project()},
        {"stress/Program.cs",
         "public class Program { private static void Run(int a, int b) { } }\n"},
        {"tool.tests/tool.tests.csproj", project(reference(R"($(RepoRoot)tool\tool.csproj)"))},
        {"tool.tests/ProgramTests.cs", tests}};
    EXPECT_EQ(out_of("tool.tests/ProgramTests.cs", files),
              "Shop.Tool.Tests.ProgramTests.Runs -calls[resolved]-> "
              "tool/Program.cs:Shop.Tool.ProgramBase.Run\n"
              "Shop.Tool.Tests.ProgramTests.Runs -instantiates[resolved]-> "
              "tool/Program.cs:Shop.Tool.Program\n");
    // With nothing that tells the two apart, the private `Run` of another class is still none.
    files["tool.tests/tool.tests.csproj"] = project();
    const auto found = out_of("tool.tests/ProgramTests.cs", files);
    EXPECT_EQ(found.find("stress/"), std::string::npos) << found;
}

TEST(CSharpKin, AFileThatAProjectIncludesIsItsOwn) {
    const std::string shared = "static class Guard { public static void Check() { } }\n";
    const Files files{
        {"shared/Guards/Guard.cs", shared},
        {"other/other.csproj", project()},
        {"other/Guard.cs", shared},
        {"app/app.csproj",
         project(R"(<Compile Include="$(SharedRoot)Guards\**\*.cs" LinkBase="Shared" />)")},
        {"app/App.cs", "namespace App;\nclass Main { void Go() { Guard.Check(); } }\n"}};
    EXPECT_EQ(out_of("app/App.cs", files),
              "App.Main.Go -calls[resolved]-> shared/Guards/Guard.cs:Guard.Check\n"
              "App.Main.Go -references[resolved]-> shared/Guards/Guard.cs:Guard\n");
}

TEST(CSharpKin, ATypeOfANamespaceAroundIsNearerThanAnAliasOutsideOfIt) {
    const Files types{{"a.cs", "namespace Shop.Http { class Row { public static int Max; } }\n"},
                      {"b.cs", "namespace Bank { class Row { public static int Max; } }\n"}};
    const auto reads = [&](const std::string& text) {
        auto files = types;
        files.emplace("use.cs", text);
        return out_of("use.cs", files);
    };
    const std::string user = "class User { int Go() => Row.Max; }\n";
    const auto to = [](const std::string& type) {
        return "Shop.Http.User.Go -reads[resolved]-> " + type + ".Max\n" +
               "Shop.Http.User.Go -references[resolved]-> " + type + "\n";
    };
    EXPECT_EQ(reads("using Row = Bank.Row;\nnamespace Shop.Http;\n" + user),
              to("a.cs:Shop.Http.Row"));
    EXPECT_EQ(reads("namespace Shop.Http;\nusing Row = Bank.Row;\n" + user), to("b.cs:Bank.Row"));
}

} // namespace
