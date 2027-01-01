// `rename` of a file whose language names files by their path: C and C++ includes, Ruby, PHP, Lua,
// Sass, CSS and HTML.
#include "moved_files.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::test::MovedFiles;
using EngineMcpMovePaths = ulsp::test::MovedFilesTest;

const MovedFiles kCases[] = {
    {.test = "AHeaderBelowAnIncludeDirectory",
     .from = "lib/include/till/open.hpp",
     .to = "lib/include/till/core/open.hpp",
     .files = {{"lib/include/till/open.hpp", "#pragma once\n#include \"lamp.hpp\"\n"
                                             "#include <vector>\nint open_till();\n"},
               {"lib/include/till/lamp.hpp", "#pragma once\n#include \"open.hpp\"\nint lit();\n"},
               {"lib/src/open.cpp", "#include \"till/open.hpp\"\n#include <till/open.hpp>\n"
                                    "int open_till() { return 1; }\n"}},
     .after = {{"lib/include/till/core/open.hpp", "#pragma once\n#include \"../lamp.hpp\"\n"
                                                  "#include <vector>\nint open_till();\n"},
               {"lib/include/till/lamp.hpp",
                "#pragma once\n#include \"core/open.hpp\"\nint lit();\n"},
               {"lib/src/open.cpp", "#include \"till/core/open.hpp\"\n"
                                    "#include <till/core/open.hpp>\n"
                                    "int open_till() { return 1; }\n"}}},
    // `lib/till.hpp` is found for "till.hpp" by its end alone, which no compiler does.
    {.test = "ASourceThatLeavesTheHeaderBesideIt",
     .from = "lib/till/open.cpp",
     .to = "lib/core/open.cpp",
     .files = {{"lib/till/open.cpp", "#include \"detail/lamp.hpp\"\nint open() { return 1; }\n"},
               {"lib/till/detail/lamp.hpp", "#pragma once\nint lit();\n"},
               {"CMakeLists.txt", "add_library(till lib/till/open.cpp)\n"}},
     .after = {{"lib/core/open.cpp",
                "#include \"../till/detail/lamp.hpp\"\nint open() { return 1; }\n"}},
     .told = {"- CMakeLists.txt:1  add_library(till lib/till/open.cpp)\n"},
     .back = false},
    // The directories a compiler is given are said in the compile command alone.
    {.test = "AHeaderThatACompileCommandFinds",
     .from = "src/core/till.h",
     .to = "src/core/desk.h",
     .files = {{"compile_commands.json",
                R"([{"file":"app/main.c","command":"cc -Isrc/core -c app/main.c"},)"
                R"({"file":"src/core/till.c","command":"cc -Isrc/core -c src/core/till.c"}])"},
               {"src/core/till.h", "int till_open(void);\n"},
               {"src/other/till.h", "int other_open(void);\n"},
               {"src/core/till.c", "#include \"till.h\"\nint till_open(void) { return 1; }\n"},
               {"app/main.c", "#include \"till.h\"\n#include <till.h>\n"
                              "int main(void) { return till_open(); }\n"}},
     .after = {{"src/core/till.c", "#include \"desk.h\"\nint till_open(void) { return 1; }\n"},
               {"app/main.c", "#include \"desk.h\"\n#include <desk.h>\n"
                              "int main(void) { return till_open(); }\n"}}},
    // `include` is where many keep their headers, and no compiler looks there by itself.
    {.test = "AHeaderThatLeavesTheDirectoriesOfTheBuild",
     .from = "src/core/till.h",
     .to = "include/till.h",
     .files = {{"compile_commands.json",
                R"([{"file":"app/main.c","command":"cc -Isrc/core -c app/main.c"}])"},
               {"src/core/till.h", "int till_open(void);\n"},
               {"app/main.c", "#include \"till.h\"\nint main(void) { return 0; }\n"}},
     .after = {{"app/main.c", "#include \"../include/till.h\"\nint main(void) { return 0; }\n"}},
     .back = false},
    // `<math.h>` is the C library's, whatever stands beside the file.
    {.test = "AHeaderThatIsCalledAsOneOfTheSystem",
     .from = "src/math.h",
     .to = "src/sums.h",
     .files = {{"src/math.h", "int add(int a);\n"},
               {"src/main.c",
                "#include <math.h>\n#include \"math.h\"\nint main(void) { return 0; }\n"}},
     .after = {{"src/main.c",
                "#include <math.h>\n#include \"sums.h\"\nint main(void) { return 0; }\n"}}},
    {.test = "AHeaderOfTheBuildAndOneBesideTheFile",
     .from = "inc/config.h",
     .to = "inc/conf.h",
     .files = {{"compile_commands.json",
                R"([{"file":"app/main.c","command":"cc -Iinc -c app/main.c"}])"},
               {"inc/config.h", "int a;\n"},
               {"app/config.h", "int b;\n"},
               {"app/main.c",
                "#include <config.h>\n#include \"config.h\"\nint main(void) { return 0; }\n"}},
     .after = {{"app/main.c",
                "#include <conf.h>\n#include \"config.h\"\nint main(void) { return 0; }\n"}}},
    {.test = "Ruby",
     .from = "lib/shop/till.rb",
     .to = "lib/shop/core/till.rb",
     .files = {{"lib/shop/till.rb", "require_relative \"lamp\"\nrequire \"json\"\n\n"
                                    "def open_till\nend\n"},
               {"lib/shop/lamp.rb", "def light\nend\n"},
               {"lib/shop.rb", "require \"shop/till\"\nrequire_relative 'shop/till'\n"},
               {"lib/a.rb", "require_relative './shop/till.rb'\n"}},
     .after = {{"lib/shop/core/till.rb", "require_relative \"../lamp\"\nrequire \"json\"\n\n"
                                         "def open_till\nend\n"},
               {"lib/shop.rb", "require \"shop/core/till\"\nrequire_relative 'shop/core/till'\n"},
               {"lib/a.rb", "require_relative './shop/core/till.rb'\n"}}},
    // Beside the file or not at all: that lib/ is on the load path is no help.
    {.test = "RubyBelowTheLoadPath",
     .from = "lib/till.rb",
     .to = "lib/desk/till.rb",
     .files = {{"lib/till.rb", "require_relative \"dep\"\nrequire \"dep\"\n"},
               {"lib/dep.rb", "D = 1\n"},
               {"lib/k.rb", "require_relative \"till\"\n"},
               {"main.rb", "require_relative \"lib/till\"\n"}},
     .after = {{"lib/desk/till.rb", "require_relative \"../dep\"\nrequire \"dep\"\n"},
               {"lib/k.rb", "require_relative \"desk/till\"\n"},
               {"main.rb", "require_relative \"lib/desk/till\"\n"}}},
    {.test = "RubyUpToTheLoadPath",
     .from = "app/x/till.rb",
     .to = "lib/till.rb",
     .files = {{"app/x/till.rb", "require_relative \"gen\"\n"}, // which nobody indexed
               {"app/x/k.rb", "require_relative \"till\"\n"}},
     .after = {{"lib/till.rb", "require_relative \"../app/x/gen\"\n"},
               {"app/x/k.rb", "require_relative \"../../lib/till\"\n"}}},
    // On the way back what goes up a directory is beside the file again, and is said as that is.
    {.test = "IncludeOfWhatNobodyIndexed",
     .from = "src/desk/till.c",
     .to = "lib/till.c",
     .files = {{".gitignore", "gen.h\n"},
               {"src/desk/gen.h", "#pragma once\n"},
               {"src/desk/till.c", "#include \"gen.h\"\nint till(void) { return 1; }\n"}},
     .after = {{"lib/till.c", "#include \"../src/desk/gen.h\"\nint till(void) { return 1; }\n"}}},
    // PHP looks for a path that begins with a dot where the program was started, and for `dep.php`
    // beside the file too.
    {.test = "PhpBesideTheFile",
     .from = "src/till.php",
     .to = "src/desk/till.php",
     .files = {{"src/till.php", "<?php\nrequire \"dep.php\";\nrequire_once('dep.php');\n"},
               {"src/dep.php", "<?php\nconst D = 4;\n"},
               {"src/k.php", "<?php\nrequire 'till.php';\n"}},
     .after = {{"src/desk/till.php", "<?php\nrequire __DIR__ . \"/../dep.php\";\n"
                                     "require_once(__DIR__ . '/../dep.php');\n"},
               {"src/k.php", "<?php\nrequire 'desk/till.php';\n"}},
     .back = false},
    {.test = "PhpThatRequiresWhatNobodyIndexed",
     .from = "public/index.php",
     .to = "web/public/index.php",
     .files = {{".gitignore", "vendor/\n"},
               {"public/index.php", "<?php\nrequire __DIR__ . \"/../vendor/autoload.php\";\n"
                                    "require_once __DIR__.'/../none/made.php';\n"},
               {"vendor/autoload.php", "<?php\nconst D = 4;\n"}},
     .after = {{"web/public/index.php", "<?php\nrequire __DIR__ . \"/../../vendor/autoload.php\";\n"
                                        "require_once __DIR__.'/../../none/made.php';\n"}}},
    {.test = "Php",
     .from = "web/till.php",
     .to = "web/core/till.php",
     .files = {{"web/till.php", "<?php\nrequire_once __DIR__ . '/lamp.php';\n"
                                "function open_till() {}\n"},
               {"web/lamp.php", "<?php\nfunction light() {}\n"},
               {"web/index.php", "<?php\nrequire __DIR__ . '/till.php';\ninclude('till.php');\n"
                                 "require \"./till.php\";\n"}},
     .after = {{"web/core/till.php", "<?php\nrequire_once __DIR__ . '/../lamp.php';\n"
                                     "function open_till() {}\n"},
               {"web/index.php", "<?php\nrequire __DIR__ . '/core/till.php';\n"
                                 "include('core/till.php');\nrequire \"./core/till.php\";\n"}}},
    {.test = "Lua",
     .from = "lua/shop/till.lua",
     .to = "lua/shop/core/till.lua",
     .files = {{"lua/shop/till.lua",
                "local lamp = require(\"shop.lamp\")\nreturn { lamp = lamp }\n"},
               {"lua/shop/lamp.lua", "return {}\n"},
               {"lua/init.lua", "local a = require(\"shop.till\")\nlocal b = require 'shop.till'\n"
                                "local c = require(\"shop/till\")\nreturn { a, b, c }\n"}},
     .after = {{"lua/init.lua",
                "local a = require(\"shop.core.till\")\nlocal b = require 'shop.core.till'\n"
                "local c = require(\"shop/core/till\")\nreturn { a, b, c }\n"}}},
    // Most of a Neovim configuration gives the module no name.
    {.test = "LuaWithoutAName",
     .from = "lua/shop/till.lua",
     .to = "lua/shop/core/till.lua",
     .files = {{"lua/shop/till.lua", "return { setup = function() end, K = 3 }\n"},
               {"init.lua",
                "require(\"shop.till\").setup({})\nlocal k = require('shop.till').K\n"
                "M.t = require(\"shop.till\")\nlocal m = { till = require 'shop.till' }\n"
                "local ok, t = pcall(require, \"shop.till\")\n"
                "local function f() return require(\"shop.till\") end\n"
                "return m, require(\"shop.till\")\n"}},
     .after = {{"init.lua",
                "require(\"shop.core.till\").setup({})\nlocal k = require('shop.core.till').K\n"
                "M.t = require(\"shop.core.till\")\n"
                "local m = { till = require 'shop.core.till' }\n"
                "local ok, t = pcall(require, \"shop.core.till\")\n"
                "local function f() return require(\"shop.core.till\") end\n"
                "return m, require(\"shop.core.till\")\n"}}},
    // Else the include below it is gone with no word.
    {.test = "AnIncludeThatIsAskedForFirst",
     .from = "src/till.h",
     .to = "src/desk/till.h",
     .files = {{"src/till.h", "int till_open(void);\n"},
               {"main.c", "#if __has_include(\"src/till.h\") && !__has_include( \"src/lamp.h\")\n"
                          "#include \"src/till.h\"\n#endif\nint main(void) { return 0; }\n"},
               {"split.c", "#if __has_include /* ours */ \\\n    ( /* or none */ \"src/till.h\")\n"
                           "#include \"src/till.h\"\n#endif\n"},
               {"behind.c", "/* optional */ #if __has_include(\"src/till.h\")\n"
                            "#include \"src/till.h\"\n#endif\n"},
               {"lines.c",
                "/* it is\n   optional */ #if 1 /* and\n */ && __has_include(\"src/till.h\")\n"
                "#include \"src/till.h\"\n#endif\n"}},
     .after = {{"main.c",
                "#if __has_include(\"src/desk/till.h\") && !__has_include( \"src/lamp.h\")\n"
                "#include \"src/desk/till.h\"\n#endif\nint main(void) { return 0; }\n"},
               {"split.c",
                "#if __has_include /* ours */ \\\n    ( /* or none */ \"src/desk/till.h\")\n"
                "#include \"src/desk/till.h\"\n#endif\n"},
               {"behind.c", "/* optional */ #if __has_include(\"src/desk/till.h\")\n"
                            "#include \"src/desk/till.h\"\n#endif\n"},
               {"lines.c",
                "/* it is\n   optional */ #if 1 /* and\n */ && __has_include(\"src/desk/till.h\")\n"
                "#include \"src/desk/till.h\"\n#endif\n"}}},
    // A string or a comment that has the words says what it said, and is told.
    {.test = "WhatOnlySpellsThatQuestion",
     .from = "src/till.h",
     .to = "src/desk/till.h",
     .files = {{"src/till.h", "int till_open(void);\n"},
               {"main.cpp",
                "#if defined(OLD) || \\\n    __has_include(\"src/till.h\") // or "
                "__has_include(\"src/till.h\")\n"
                "#include \"src/till.h\"\n#endif\n"
                "const char* one = R\"(__has_include(\"src/till.h\"))\";\n"
                "const char* two = R\"(\n#if __has_include(\"src/till.h\")\n#endif\n)\";\n"
                "// __has_include(\"src/till.h\")\n"}},
     .after = {{"main.cpp",
                "#if defined(OLD) || \\\n    __has_include(\"src/desk/till.h\") // or "
                "__has_include(\"src/till.h\")\n"
                "#include \"src/desk/till.h\"\n#endif\n"
                "const char* one = R\"(__has_include(\"src/till.h\"))\";\n"
                "const char* two = R\"(\n#if __has_include(\"src/till.h\")\n#endif\n)\";\n"
                "// __has_include(\"src/till.h\")\n"}},
     .told = {"- main.cpp:5  const char* one", "- main.cpp:7  #if", "- main.cpp:10  //"}},
    // `"till.h"` and `<till.h>` are one header here, and each is asked for in its own way.
    {.test = "AnIncludeThatIsAskedForByOtherQuotes",
     .from = "src/till.h",
     .to = "src/desk/till.h",
     .files = {{"compile_commands.json", R"([{"file":"main.c","command":"cc -Isrc -c main.c"}])"},
               {"src/till.h", "int till_open(void);\n"},
               {"main.c", "#if __has_include(\"till.h\")\n#include <till.h>\n#endif\n"
                          "int main(void) { return 0; }\n"}},
     .after = {{"main.c", "#if __has_include(\"desk/till.h\")\n#include <desk/till.h>\n#endif\n"
                          "int main(void) { return 0; }\n"}}},
    {.test = "AMacroWhoseNameEndsLikeThatQuestion",
     .from = "src/till.h",
     .to = "src/desk/till.h",
     .files = {{"src/till.h", "int till_open(void);\n"},
               {"main.c", "#define my__has_include(x) 1\n#if my__has_include(\"src/till.h\")\n"
                          "#include \"src/till.h\"\n#endif\nint main(void) { return 0; }\n"}},
     .after = {{"main.c", "#define my__has_include(x) 1\n#if my__has_include(\"src/till.h\")\n"
                          "#include \"src/desk/till.h\"\n#endif\nint main(void) { return 0; }\n"}}},
    // Nobody indexed it, and it is asked for all the same.
    {.test = "AnIncludeOfWhatNobodyIndexedThatIsAskedForFirst",
     .from = "src/desk/till.c",
     .to = "lib/till.c",
     .files = {{".gitignore", "gen.h\n"},
               {"src/desk/gen.h", "#pragma once\n"},
               {"src/desk/till.c", "#if __has_include(\"gen.h\")\n#include \"gen.h\"\n#endif\n"
                                   "int till(void) { return 1; }\n"}},
     .after = {{"lib/till.c", "#if __has_include(\"../src/desk/gen.h\")\n"
                              "#include \"../src/desk/gen.h\"\n#endif\n"
                              "int till(void) { return 1; }\n"}}},
    // Sass calls a module what its file is called.
    {.test = "Sass",
     .from = "css/theme/colors.scss",
     .to = "css/core/paint.scss",
     .files = {{"css/theme/colors.scss", "@use \"base\";\n$red: base.$red;\n"},
               {"css/theme/base.scss", "$red: red;\n"},
               {"css/main.scss", "@use \"theme/colors\";\n@use \"./theme/colors\" as c;\n"
                                 "@import 'theme/colors';\na { color: colors.$red; }\n"}},
     .after = {{"css/core/paint.scss", "@use \"../theme/base\";\n$red: base.$red;\n"},
               {"css/main.scss", "@use \"core/paint\" as colors;\n@use \"./core/paint\" as c;\n"
                                 "@import 'core/paint';\na { color: colors.$red; }\n"}},
     .back = false},
    {.test = "ASassModuleThatHasANameOrOnlySeemsTo",
     .from = "colors.scss",
     .to = "css/paint.scss",
     .files = {{"colors.scss", "$red: red !default;\n"},
               {"a.scss", "@use \"colors\"\tas c;\na { color: c.$red; }\n"},
               {"b.scss", "@use \"colors\" /* ours */ as c;\na { color: c.$red; }\n"},
               {"c.scss", "@use \"colors\" with ($red: \"x as y\");\na { color: colors.$red; }\n"},
               {"d.scss", "@use \"colors\" as *;\na { color: $red; }\n"}},
     .after = {{"a.scss", "@use \"css/paint\"\tas c;\na { color: c.$red; }\n"},
               {"b.scss", "@use \"css/paint\" /* ours */ as c;\na { color: c.$red; }\n"},
               {"c.scss", "@use \"css/paint\" as colors with ($red: \"x as y\");\n"
                          "a { color: colors.$red; }\n"},
               {"d.scss", "@use \"css/paint\" as *;\na { color: $red; }\n"}},
     .back = false},
    // It calls it what the URL says, and not the file: `index` for `theme/index`.
    {.test = "ASassIndexThatIsCalledByItsUrl",
     .from = "css/theme/index.scss",
     .to = "css/theme/colors.scss",
     .files = {{"css/theme/index.scss", "$red: red;\n"},
               {"css/main.scss", "@use \"./theme/index\";\na { color: index.$red; }\n"}},
     .after = {{"css/main.scss", "@use \"./theme/colors\" as index;\na { color: index.$red; }\n"}},
     .back = false},
    {.test = "ASassIndexThatHasTwoNames",
     .from = "theme/_index.scss",
     .to = "./colors.scss",
     .files = {{"theme/_index.scss", "$red: red;\n"},
               {"a.scss", "@use \"theme/index\";\na { color: index.$red; }\n"},
               {"b.scss", "@use \"theme\";\na { color: theme.$red; }\n"}},
     .after = {{"a.scss", "@use \"colors\" as index;\na { color: index.$red; }\n"},
               {"b.scss", "@use \"colors\" as theme;\na { color: theme.$red; }\n"}},
     .back = false},
    {.test = "ASassPartialWithItsEnding",
     .from = "theme",
     .to = "look",
     .files = {{"theme/_colors.sass", "$red: red\n"},
               {"theme/_lamps.scss", "$dim: gray;\n"},
               {"main.scss", "@use \"theme/colors.sass\";\n@use \"theme/lamps.scss\";\n"
                             "a { color: colors.$red; }\n"}},
     .after = {{"main.scss", "@use \"look/colors.sass\";\n@use \"look/lamps.scss\";\n"
                             "a { color: colors.$red; }\n"}}},
    {.test = "ASassPartial",
     .from = "css/theme/_colors.scss",
     .to = "css/core/_colors.scss",
     .files = {{"css/theme/_colors.scss", "$red: red;\n"},
               {"css/main.scss", "@use \"theme/colors\";\na { color: colors.$red; }\n"}},
     .after = {{"css/main.scss", "@use \"core/colors\";\na { color: colors.$red; }\n"}}},
    {.test = "APage",
     .from = "web/js/till.js",
     .to = "web/js/core/till.js",
     .files = {{"web/js/till.js", "export const open = 1\n"},
               {"web/index.html",
                "<html><head><script src=\"js/till.js\"></script></head></html>\n"}},
     .after = {{"web/index.html",
                "<html><head><script src=\"js/core/till.js\"></script></head></html>\n"}}},
};

TEST_P(EngineMcpMovePaths, EveryImportFollowsTheFile) {
    moves_there_and_back(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Cases, EngineMcpMovePaths, ::testing::ValuesIn(kCases),
                         [](const auto& c) { return c.param.test; });

} // namespace
