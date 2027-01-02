// What the resolver makes of the imports of each language: the file they lead to, however they are
// written. By paths alone: import_files_test.cpp.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis {
namespace {

using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, files);
    return test::reference_edges(g);
}

TEST(SassPartials, AModuleIsFoundInItsPartial) {
    const Files sheets{{"css/main.scss", "@use \"theme/colors\";\n@use 'base.scss';\n"},
                       {"css/theme/_colors.scss", "$red: red;\n"},
                       {"css/_base.scss", "$blue: blue;\n"}};
    const auto found = edges(sheets);
    EXPECT_NE(found.find("css/main.scss -imports[resolved]-> css/theme/_colors.scss\n"),
              std::string::npos)
        << found;
    EXPECT_NE(found.find("css/main.scss -imports[resolved]-> css/_base.scss\n"), std::string::npos)
        << found;
}

// "It's not clear which file to import", says Sass, and takes neither.
TEST(SassPartials, OfAFileAndAPartialOfItsNameNoneIsProven) {
    for (const auto& [file, partial] : {std::pair{"colors.scss", "_colors.scss"},
                                        std::pair{"colors/index.scss", "colors/_index.scss"}}) {
        const Files sheets{{"main.scss", "@use \"colors\";\n"},
                           {file, "$red: red;\n"},
                           {partial, "$red: blue;\n"}};
        const auto found = edges(sheets);
        EXPECT_EQ(found.find("main.scss -imports["), std::string::npos) << found;
    }
}

// Sass looks in a directory of the name last, and there for a partial or a file as well.
TEST(SassPartials, AnIndexOfTheDirectoryIsLast) {
    for (const std::vector<std::string>& there : {std::vector<std::string>{"colors/_index.scss"},
                                                  {"colors/index.scss"},
                                                  {"_colors.scss", "colors/_index.scss"},
                                                  {"_colors.scss", "colors/index.scss"},
                                                  {"colors.scss", "colors/_index.scss"}}) {
        Files sheets{{"main.scss", "@use \"theme/colors\";\n"}};
        for (const auto& path : there) {
            sheets["theme/" + path] = "$red: red;\n";
        }
        EXPECT_EQ(edges(sheets), "main.scss -imports[resolved]-> theme/" + there.front() + "\n");
    }
}

// With its ending the name is a file's or a partial's, and a directory called so is none of it.
TEST(SassPartials, ANameWithItsEndingIsNoDirectory) {
    for (const std::string index : {"index.scss", "_index.scss"}) {
        const Files sheets{{"main.scss", "@use \"colors.scss\";\n"},
                           {"colors.scss/" + index, "$red: red;\n"}};
        EXPECT_EQ(edges(sheets).find("main.scss -imports["), std::string::npos) << edges(sheets);
        auto partial = sheets;
        partial["_colors.scss"] = "$red: red;\n";
        EXPECT_EQ(edges(partial), "main.scss -imports[resolved]-> _colors.scss\n");
    }
}

// The import says no `_`: what waits for the partial has to be told by its name.
TEST(SassPartials, APartialThatComesLater) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, {{"main.scss", "@use \"colors\";\n"}});
    test::feed(g, "_colors.scss", "$red: red;\n");
    g.settle();
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("main.scss -imports[resolved]-> _colors.scss\n"), std::string::npos)
        << found;
    test::load(g, {{"far.scss", "@use \"lamps\";\n"}, {"lamps/_index.scss", "$dim: dim;\n"}});
    test::feed(g, "_lamps.scss", "$dim: dim;\n");
    g.settle();
    const auto then = test::reference_edges(g);
    EXPECT_NE(then.find("far.scss -imports[resolved]-> _lamps.scss\n"), std::string::npos) << then;
    EXPECT_EQ(then.find("far.scss -imports[resolved]-> lamps/"), std::string::npos) << then;
}

// `require` is no function, and half of PHP writes it as one.
TEST(PhpIncludes, InParenthesesAreImportsToo) {
    for (const std::string word : {"require", "require_once", "include", "include_once"}) {
        for (const std::string path :
             {"('till.php')", " (\"./till.php\")", "(__DIR__ . '/till.php')"}) {
            const auto found = edges({{"web/index.php", "<?php\n" + word + path + ";\n"},
                                      {"web/till.php", "<?php\nfunction open_till() {}\n"}});
            EXPECT_NE(found.find("web/index.php -imports[resolved]-> web/till.php\n"),
                      std::string::npos)
                << word << path << "\n"
                << found;
        }
    }
    EXPECT_EQ(edges({{"web/index.php", "<?php\nrequire($path);\nrequire('till' . $end);\n"},
                     {"web/till.php", "<?php\nfunction open_till() {}\n"}})
                  .find("-imports["),
              std::string::npos);
}

// Ruby looks for it beside the file and nowhere else: from the load path it is a LoadError.
TEST(RubyRequires, ARelativeOneIsOfTheFilesOwnDirectory) {
    const Files files{{"lib/desk/till.rb", "require_relative \"dep\"\n"},
                      {"lib/dep.rb", "class Dep; end\n"},
                      {"app/dep.rb", "class Dep; end\n"},
                      {"dep.rb", "class Dep; end\n"}};
    EXPECT_EQ(edges(files).find("-imports["), std::string::npos) << edges(files);
    auto beside = files;
    beside["lib/desk/dep.rb"] = "class Dep; end\n";
    EXPECT_NE(edges(beside).find("lib/desk/till.rb -imports[resolved]-> lib/desk/dep.rb\n"),
              std::string::npos)
        << edges(beside);
    auto loaded = files;
    loaded["lib/desk/till.rb"] = "require \"dep\"\n";
    EXPECT_NE(edges(loaded).find("lib/desk/till.rb -imports[resolved]-> lib/dep.rb\n"),
              std::string::npos)
        << edges(loaded);
}

// What is on the load path is a gem's `lib`, and `test` or `spec` where its tests run: of a file
// beside the importer anywhere else, `require "json"` is Ruby's own.
TEST(RubyRequires, OneOfTheLoadPathIsNotTheFileBesideIt) {
    const std::string dep = "class Dep; end\n";
    const auto found = edges({{"lib/shop/read.rb", "require \"json\"\nrequire \"till\"\n"
                                                   "require \"shop/lamp\"\n"},
                              {"lib/shop/json.rb", dep},
                              {"lib/shop/till.rb", dep},
                              {"lib/shop/lamp.rb", dep},
                              {"lib/till.rb", dep},
                              {"tools/run.rb", "require \"kit\"\n"},
                              {"tools/kit.rb", dep},
                              {"gems/a/lib/a.rb", "require \"a/json\"\n"},
                              {"gems/a/lib/a/json.rb", dep},
                              {"gems/a/test/a_test.rb", "require \"helper\"\n"},
                              {"gems/a/test/helper.rb", dep}});
    for (const std::string edge : {"lib/shop/read.rb -imports[resolved]-> lib/till.rb",
                                   "lib/shop/read.rb -imports[resolved]-> lib/shop/lamp.rb",
                                   "gems/a/lib/a.rb -imports[resolved]-> gems/a/lib/a/json.rb",
                                   "gems/a/test/a_test.rb -imports[resolved]-> "
                                   "gems/a/test/helper.rb"}) {
        EXPECT_NE(found.find(edge + "\n"), std::string::npos) << edge << "\n in\n" << found;
    }
    for (const std::string file : {"lib/shop/json.rb", "lib/shop/till.rb", "tools/kit.rb"}) {
        EXPECT_EQ(found.find("-imports[resolved]-> " + file + "\n"), std::string::npos) << found;
    }
}

/// A module at a root of the workspace, one of its name in a project inside, and who loads it
/// there and from a file below the root itself.
struct TwoProjects {
    std::string what;
    std::string module; // below `root`, and below `inner/` and that
    std::string root;
    std::string text; // of the module
    std::string use;
    std::string extension;

    friend void PrintTo(const TwoProjects& two, std::ostream* out) { *out << two.what; }
};

class ModulesOfAProjectInside : public testing::TestWithParam<TwoProjects> {};

TEST_P(ModulesOfAProjectInside, AreEitherOfTheTwo) {
    const auto& two = GetParam();
    const auto own = two.root + two.module;
    const auto inside = "inner/" + own;
    const auto user = "inner/" + two.root + "desk/use" + two.extension;
    const auto imports = [&](const std::string& from, const std::string& to) {
        return from + " -imports[resolved]-> " + to + "\n";
    };
    Files files{{own, two.text}, {user, two.use}};
    const auto alone = edges(files);
    EXPECT_NE(alone.find(imports(user, own)), std::string::npos) << alone;
    files[inside] = two.text;
    const auto both = edges(files);
    EXPECT_EQ(both.find(imports(user, own)), std::string::npos) << both;
    EXPECT_EQ(both.find(imports(user, inside)), std::string::npos) << both;
    // Below the root itself it is the root's, whatever lies beside who asks.
    const auto below = two.root + "desk/use" + two.extension;
    const auto here = edges({{own, two.text},
                             {inside, two.text},
                             {two.root + "desk/" + two.module, two.text},
                             {below, two.use}});
    EXPECT_NE(here.find(imports(below, own)), std::string::npos) << here;
}

INSTANTIATE_TEST_SUITE_P(
    EachLanguage, ModulesOfAProjectInside,
    testing::Values(
        TwoProjects{"Lua", "kit.lua", "lua/", "local M = {}\nfunction M.go() end\nreturn M\n",
                    "local kit = require('kit')\nkit.go()\n", ".lua"},
        TwoProjects{"Perl", "Kit.pm", "lib/", "package Kit;\nsub go { 1 }\n1;\n",
                    "use Kit;\nKit::go();\n", ".pm"},
        TwoProjects{"Haskell", "Kit.hs", "src/", "module Kit where\ngo = 1\n",
                    "module Use where\nimport Kit\nrun = go\n", ".hs"},
        TwoProjects{"Ruby", "kit.rb", "lib/", "class Kit; end\n", "require \"kit\"\n", ".rb"}));

// Blanks may stand around the dots of a name, and a line may end there.
TEST(PythonImports, WithBlanksInAName) {
    for (const std::string code :
         {"import app . till", "from app . till import open", "import app. \\\n    till as t"}) {
        const auto found =
            edges({{"main.py", code + "\n"}, {"app/till.py", "def open():\n    pass\n"}});
        EXPECT_NE(found.find("main.py -imports[resolved]-> app/till.py\n"), std::string::npos)
            << code << "\n"
            << found;
    }
}

// And what it binds is the name without them: in the file, and of the module by a `global`.
TEST(PythonImports, WithBlanksInANameBindIt) {
    const auto of = [](const std::string& code) {
        return edges({{"main.py", code}, {"app/till.py", "def open():\n    pass\n"}});
    };
    const std::string uses = "\n\ndef go():\n    app.till.open()\n";
    const auto found = of("import app . till\n" + uses);
    EXPECT_NE(found.find("main.py:go -calls[resolved]-> app/till.py:open\n"), std::string::npos)
        << found;
    const std::string inside = "def load():\n    global app\n    import ";
    for (const auto& above : {std::string("import "), inside}) {
        const auto plain = of(above + "app.till\n" + uses);
        for (const std::string name : {"app . till", "app. \\\n    till"}) {
            EXPECT_EQ(of(above + name + "\n" + uses), plain) << above << name;
        }
    }
}

// What a module is run for has no name, and is needed all the same.
TEST(ScriptRequires, OfEveryForm) {
    for (const std::string code :
         {"require('./till');", "try { require('./till'); } catch {}", "if (x) require('./till');",
          "require(`./till`);", "const { open } = require(`./till`);", "import(`./till`);",
          "module.require('./till');", "const till = module.require('./till');",
          "import(/* webpackChunkName: \"a\" */ './till');", "import(\n  // lazy\n  './till'\n);",
          "const { open } = await import(/* a */ /* b */ './till');", "require(/* a */ './till');",
          "const till = require(/* a */ './till');", "module.require(/* a */ `./till`);",
          "import('./till' /* a */);"}) {
        for (const std::string file : {"src/main.js", "src/main.ts", "src/main.tsx"}) {
            const auto found =
                edges({{file, code + "\n"}, {"src/till.js", "module.exports = { open() {} };\n"}});
            EXPECT_NE(found.find(file + " -imports[resolved]-> src/till.js\n"), std::string::npos)
                << code << "\n"
                << found;
        }
    }
    for (const std::string code :
         {"require(`./${name}`);", "require(name);", "import(/* './till' */ name, './till');",
          "shop.require('./till');", "function load(require) { require('./till'); }",
          "function load(module) { module.require('./till'); }"}) {
        const auto found = edges(
            {{"src/main.js", code + "\n"}, {"src/till.js", "module.exports = { open() {} };\n"}});
        EXPECT_EQ(found.find("-imports["), std::string::npos) << code << "\n" << found;
    }
}

TEST(ScriptRequires, OfJsonThatComesLater) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, {{"src/main.js", "const cfg = require('./cfg');\n"}});
    test::feed(g, "src/cfg.json", "{\"a\": 1}\n");
    g.settle();
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("src/main.js -imports[resolved]-> src/cfg.json\n"), std::string::npos)
        << found;
}

// Wherever a value may stand, each `require` is one import, with a name for it or without.
TEST(LuaRequires, OfEveryForm) {
    const std::vector<std::string> forms{"local t = %",
                                         "local t, u = %, 1",
                                         "local a, t = 1, %",
                                         "%",
                                         "return %",
                                         "return 1, %",
                                         "return %, 1",
                                         "%.setup({})",
                                         "%:open()",
                                         "local k = %.K",
                                         "print(%.K)",
                                         "%()",
                                         "M.t = %",
                                         "t = %",
                                         "M.a, M.b = 1, %",
                                         "local m = { till = % }",
                                         "local m = { % }",
                                         "m[%] = 1",
                                         "if % then end",
                                         "if x then % end",
                                         "x = y and %",
                                         "for _, v in % do end",
                                         "for _, v in ipairs(%) do end",
                                         "local function f() return % end",
                                         "local f = function() %.setup() end",
                                         "local function f() M.t = % end"};
    const auto filled = [](std::string form, const std::string& with) {
        return form.replace(form.find('%'), 1, with) + "\n";
    };
    const auto expect_one = [](const std::string& file, const std::string& till,
                               const std::string& code) {
        const auto found = edges({{file, code}, {till, "return { K = 1 }\n"}});
        EXPECT_NE(found.find(file + " -imports[resolved]-> " + till + "\n"), std::string::npos)
            << code << found;
        const auto facts = test::extract(file.substr(file.find('.') + 1), code);
        EXPECT_EQ(facts.imports.size(), 1U) << code;
    };
    for (const auto& form : forms) {
        for (const std::string call : {"require('app.till')", "require 'app.till'"}) {
            expect_one("main.lua", "app/till.lua", filled(form, call));
        }
        expect_one("main.luau", "app/till.luau", filled(form, "require('./app/till')"));
    }
    for (const std::string code : {"local ok, t = pcall(require, '%')", "pcall(require, '%')"}) {
        expect_one("main.lua", "app/till.lua", filled(code, "app.till"));
        expect_one("main.luau", "app/till.luau", filled(code, "./app/till"));
    }
    for (const std::string code :
         {"local t = vim.npcall(require, '%')", "local t = vim.F.npcall(require, '%')"}) {
        expect_one("main.lua", "app/till.lua", filled(code, "app.till"));
    }
}

TEST(LuaRequires, OfNothingElse) {
    for (const std::string code :
         {"load('app.till')", "local t = require(name)", "M.require('app.till')",
          "require('app.' .. name)", "pcall(load, 'app.till')",
          // What a function does with a `require` that it is given, only its body says.
          "notpcall(require, 'app.till')", "M.pcall(require, 'app.till')",
          "xpcall(require, 'app.till')"}) {
        for (const std::string language : {"lua", "luau"}) {
            EXPECT_EQ(test::extract(language, code + "\n").imports.size(), 0U) << code;
        }
    }
}

} // namespace
} // namespace ulsp::analysis
