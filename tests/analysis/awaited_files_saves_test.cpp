// The file that an import means and that comes later: an agent writes `import './till.service'`
// before it writes till.service.ts, and protoc its till.pb.h whenever it runs. What an import waits
// for are the files that its resolution looked for, whatever a tsconfig or a package.json calls
// them, and no others.
#include "one_save.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Save;

/// Nothing in it that anybody asked for by name: the import alone says that it is waited for.
const std::string kModule = "globalThis.ready = true;\n";

/// `use.ts` imports `spec`; then the file at `path` comes.
Save comes(std::string name, const std::string& spec, const std::string& path,
           test::Project others = {}) {
    others.insert({"app/use.ts", "import '" + spec + "';\n"});
    return {std::move(name), std::move(others), {{path, kModule}}};
}

test::Project package(const std::string& says) {
    return {{"p/package.json", R"({"name": "@acme/p", )" + says + "}"}};
}

test::Project tsconfig(const std::string& paths) {
    return {
        {"tsconfig.json", R"({"compilerOptions": {"baseUrl": ".", "paths": {)" + paths + "}}}"}};
}

test::Project with(test::Project files, const std::string& path) {
    files.insert({path, kModule});
    return files;
}

const std::vector<Save> kSaves{
    comes("OfItsName", "./till", "app/till.ts"),
    comes("WithADotInItsName", "./till.service", "app/till.service.ts"),
    comes("WithADotInItsNameBelow", "../web/till.service", "web/till.service.ts"),
    comes("WithADotInItsNameAtTheRoot", "../till.service", "till.service.ts"),
    comes("WithASpaceInItsName", "./till page", "app/till page.ts"),
    comes("WithADotBeforeItsName", "./.till", "app/.till.ts"),
    comes("OfItsTypesAlone", "./till", "app/till.d.ts"),
    comes("OfTypeScriptForItsJs", "./till.gen.js", "app/till.gen.ts"),
    comes("OfADirectory", "./till", "app/till/index.ts"),
    comes("OfADirectoryWithADotInItsName", "./till.web", "app/till.web/index.ts"),
    comes("OfTheDirectoryAbove", "..", "index.ts"),
    comes("BeforeTheOneThatWasFound", "./till.web", "app/till.web.ts",
          {{"app/till.web.js", kModule}}),
    comes("OfTheBaseUrl", "web/till.page", "web/till.page.ts", tsconfig("")),
    comes("OfAPathOfTheProject", "@till", "web/main.ts", tsconfig(R"("@till": ["web/main.ts"])")),
    comes("OfAPatternOfTheProject", "@web/till", "web/till-page.ts",
          tsconfig(R"("@web/*": ["web/*-page.ts"])")),
    comes("OfTheSecondPathOfTheProject", "@till", "web/old.ts",
          tsconfig(R"("@till": ["web/new.ts", "web/old.ts"])")),
    comes("OfAnExport", "@acme/p/till", "p/src/clock.ts",
          package(R"("exports": {"./till": "./src/clock.ts", "./door": "./src/door.ts"})")),
    comes("OfAnExportWithADotInItsName", "@acme/p/till", "p/src/till.web.ts",
          package(R"("exports": {"./till": "./src/till.web.js"})")),
    comes("OfAPatternOfExports", "@acme/p/till", "p/src/till-page.ts",
          package(R"("exports": {"./*": "./src/*-page.ts"})")),
    comes("OfASourceOfAnExport", "@acme/p/till", "p/src/clock.ts",
          package(R"("exports": {"./till": "./dist/clock.js"})")),
    comes("OfAnExportBeforeTheOneThatWasFound", "@acme/p", "p/src/new.ts",
          with(package(R"("exports": {".": {"import": "./src/new.ts", "default": "./old.ts"}})"),
               "p/old.ts")),
    comes("OfTheMainOfAPackage", "@acme/p", "p/src/clock.ts",
          package(R"("main": "./dist/clock.js")")),
    comes("OfTheSourcesOfAPackage", "@acme/p", "p/src/index.ts", package(R"("version": "1.0.0")")),
    comes("OfANameOfThePackageItself", "#web/till", "web/till-page.ts",
          {{"package.json", R"({"name": "app", "imports": {"#web/*": "./web/*-page.ts"}})"}}),
    {"OfAHeaderThatIsGenerated",
     {{"use.cc", "#include \"till.pb.h\"\nint used;\n"}},
     {{"till.pb.h", "#pragma once\n"}}},
    {"OfPhp",
     {{"use.php", "<?php\nrequire 'till.inc.php';\n"}},
     {{"till.inc.php", "<?php\n$ready = true;\n"}}},
    {"OfRuby", {{"use.rb", "require_relative 'till.gen'\n"}}, {{"till.gen.rb", "$ready = true\n"}}},
    {"OfAProjectOfPythonBesideTheOneAtTheRoot",
     {{"app/models.py", "def run():\n    return 1\n"},
      {"backend/app/main.py", "from app.models import run\n\nrun()\n"}},
     {{"backend/app/models.py", "def run():\n    return 2\n"}}},
    {"OfAProjectOfLuaBesideTheOneAtTheRoot",
     {{"lua/kit.lua", "local M = {}\nfunction M.go() end\nreturn M\n"},
      {"inner/lua/desk/use.lua", "local kit = require('kit')\nkit.go()\n"}},
     {{"inner/lua/kit.lua", "local M = {}\nfunction M.go() end\nreturn M\n"}}},
    {"OfAModuleOfRustWithAnEscapedName",
     {{"src/lib.rs", "mod r#type;\nuse r#type::text;\nfn run() { text(); }\n"}},
     {{"src/type.rs", "pub fn text() {}\n"}}}};

class AwaitedFiles : public testing::TestWithParam<Save> {};

TEST_P(AwaitedFiles, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(AwaitedFiles, LeaveWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

INSTANTIATE_TEST_SUITE_P(EachWay, AwaitedFiles, testing::ValuesIn(kSaves),
                         [](const auto& run) { return run.param.name; });

/// A package with 1,000 names of its own, and a file that imports one of them.
struct Names {
    std::string key;
    std::string prefix;
    std::string spec;
};

class AwaitedOfAPackage : public testing::TestWithParam<Names> {};

// 20,000 imports of a package with 80,000 names took 4 GB: each held on to the files of all.
TEST_P(AwaitedOfAPackage, AnImportWaitsForTheFilesOfNoOtherName) {
    const auto& [key, prefix, spec] = GetParam();
    const auto name = [&](const std::string& called, const std::string& file) {
        return "\"" + prefix + called + "\": \"./src/" + file + ".ts\"";
    };
    std::string names = name("till", "clock") + ", " + name("w*", "w*");
    for (int i = 0; i < 1000; ++i) {
        names += ", " + name("n" + std::to_string(i), "f" + std::to_string(i));
    }
    graph::CodeGraph graph{parse::LanguageRegistry::builtin()};
    test::load(graph, {{"package.json", R"({"name": "p", ")" + key + "\": {" + names + "}}"},
                       {"use.ts", "import '" + spec + "';\n"}});
    const auto file = graph.resolver().find("use.ts");
    ASSERT_TRUE(file);
    const auto stems = graph.resolver().resolution(*file).import_stems;
    EXPECT_NE(std::ranges::find(stems, "clock"), stems.end());
    EXPECT_LT(stems.size(), 8U);
}

INSTANTIATE_TEST_SUITE_P(OfAPackage, AwaitedOfAPackage,
                         testing::Values(Names{"exports", "./", "p/till"},
                                         Names{"imports", "#", "#till"}),
                         [](const auto& run) { return run.param.key; });

} // namespace
