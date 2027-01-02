// Lua, Luau: what `require` gives is what the file returns. A function that another file adds to a
// table called the same is one of it where that file has the table from the same module, or where
// the table is a global, and once that file has run. Elsewhere, in every language whose files see
// only what they import, a name of another file is a guess.
#include "edge_cases.hpp"

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class HandedTables : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(HandedTables, HaveTheirOwnFunctions) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kKit = "local Kit = {}\nfunction Kit.near() end\nreturn Kit\n";
const std::string kOther = "local Kit = {}\nfunction Kit.far() end\nreturn Kit\n";

/// `run` of main.lua is `body` below `require`, beside `files`: does it call `to`?
EdgeCase lua(const char* what, std::map<std::string, std::string> files, const std::string& head,
             const std::string& body, const std::string& to, const char* expected) {
    files.emplace("main.lua", head + "\nlocal function run()\n  " + body + "\nend\n");
    return {what, std::move(files), "main.lua:run", to, expected};
}

const std::string kTake = "local Kit = require('kit')";
const std::string kMore = kTake + "\nfunction Kit.far() end\nreturn Kit\n";
const std::string kGlobalKit = "Kit = {}\nfunction Kit.near() end\nreturn Kit\n";

INSTANTIATE_TEST_SUITE_P(
    Lua, HandedTables,
    ::testing::Values(
        lua("its own", {{"kit.lua", kKit}, {"other.lua", kOther}}, kTake, "Kit.near()",
            "kit.lua:Kit.near", "certain"),
        lua("another file's table of the name", {{"kit.lua", kKit}, {"other.lua", kOther}}, kTake,
            "Kit.far()", "other.lua:Kit.far", "candidate"),
        lua("a module that is another one",
            {{"kit.lua", "return require('pkg.real')\n"}, {"pkg/real.lua", kOther}}, kTake,
            "Kit.far()", "pkg/real.lua:Kit.far", "certain"),
        lua("a module that may be another one",
            {{"kit.lua", "if x then return {go = go} end\nreturn require('pkg.real')\n"},
             {"pkg/real.lua", kOther}},
            kTake, "Kit.far()", "pkg/real.lua:Kit.far", "candidate"),
        lua("one that is another one by its name",
            {{"kit.lua", "local Real = require('pkg.real')\nreturn Real\n"},
             {"pkg/real.lua", kOther}},
            kTake, "Kit.far()", "pkg/real.lua:Kit.far", "certain"),
        lua("that and a function more",
            {{"kit.lua", "local Real = require('pkg.real')\nfunction Real.near() end\nreturn "
                         "Real\n"},
             {"pkg/real.lua", kOther}},
            kTake, "Kit.near()\n  Kit.far()", "pkg/real.lua:Kit.far", "certain"),
        lua("the function more",
            {{"kit.lua", "local Real = require('pkg.real')\nfunction Real.near() end\nreturn "
                         "Real\n"},
             {"pkg/real.lua", kOther}},
            kTake, "Kit.near()\n  Kit.far()", "kit.lua:Real.near", "certain"),
        lua("a module that only uses the other one",
            {{"kit.lua", "local Real = require('pkg.real')\n" + kKit}, {"pkg/real.lua", kOther}},
            kTake, "Kit.far()", "pkg/real.lua:Kit.far", "candidate"),
        lua("a variable that no longer has the other one",
            {{"kit.lua", "local Real = require('pkg.real')\nReal = {}\nreturn Real\n"},
             {"pkg/real.lua", kOther}},
            kTake, "Kit.far()", "pkg/real.lua:Kit.far", "candidate"),
        lua("a table with a metatable",
            {{"kit.lua", "local Kit, Row = {}, {}\nfunction Kit.near() end\n"
                         "function Row.near() end\nreturn setmetatable(Kit, {})\n"}},
            "local kit = require('kit')", "kit.near()", "kit.lua:Kit.near", "certain"),
        lua("what a third file adds to the module's table, which nothing says has run",
            {{"kit.lua", kKit}, {"more.lua", kMore}}, kTake, "Kit.far()", "more.lua:Kit.far",
            "candidate"),
        lua("what a third file adds that this one requires too",
            {{"kit.lua", kKit}, {"more.lua", kMore}}, kTake + "\nrequire('more')", "Kit.far()",
            "more.lua:Kit.far", "certain"),
        lua("that it requires in the function", {{"kit.lua", kKit}, {"more.lua", kMore}}, kTake,
            "local more = require('more')\n  Kit.far()", "more.lua:Kit.far", "certain"),
        // Known limit: of one that binds no name nothing says which block it is in.
        lua("the same without a name for it", {{"kit.lua", kKit}, {"more.lua", kMore}}, kTake,
            "require('more')\n  Kit.far()", "more.lua:Kit.far", "candidate"),
        lua("that it may require", {{"kit.lua", kKit}, {"more.lua", kMore}},
            kTake + "\nif x then\n  require('more')\nend", "Kit.far()", "more.lua:Kit.far",
            "candidate"),
        lua("that it asks for something", {{"kit.lua", kKit}, {"more.lua", kMore}},
            kTake + "\nrequire('more').far()", "Kit.far()", "more.lua:Kit.far", "candidate"),
        lua("that another function requires", {{"kit.lua", kKit}, {"more.lua", kMore}},
            kTake + "\nlocal function load() require('more') end", "Kit.far()", "more.lua:Kit.far",
            "candidate"),
        lua("what the file adds itself", {{"kit.lua", kKit}}, kTake + "\nfunction Kit.far() end",
            "Kit.far()", "main.lua:Kit.far", "certain"),
        lua("what one adds to another module's table",
            {{"kit.lua", kKit},
             {"kat.lua", kKit},
             {"more.lua", "local Kit = require('kat')\nfunction Kit.far() end\nreturn Kit\n"}},
            kTake + "\nrequire('more')", "Kit.far()", "more.lua:Kit.far", "candidate"),
        lua("or to one that it gives the name later",
            {{"kit.lua", kKit},
             {"kat.lua", kKit},
             {"more.lua", kTake + "\nKit.near()\nlocal Kit = require('kat')\n"
                                  "function Kit.far() end\nreturn Kit\n"}},
            kTake + "\nrequire('more')", "Kit.far()", "more.lua:Kit.far", "candidate"),
        lua("and who does not take the module", {{"kit.lua", kKit}, {"more.lua", kMore}},
            "local x = 1", "Kit.far()", "more.lua:Kit.far", "candidate"),
        lua("a function more of a global table, which nothing says has run",
            {{"kit.lua", kGlobalKit}, {"more.lua", "function Kit.far() end\n"}}, kTake, "Kit.far()",
            "more.lua:Kit.far", "candidate"),
        lua("one of a file that has",
            {{"kit.lua", kGlobalKit}, {"more.lua", "function Kit.far() end\n"}},
            kTake + "\nrequire('more')", "Kit.far()", "more.lua:Kit.far", "certain"),
        lua("of a global table that the module does not return",
            {{"kit.lua", "local M = {}\nfunction M.near() end\nreturn M\n"},
             {"more.lua", "function Kit.far() end\n"}},
            kTake + "\nrequire('more')", "Kit.far()", "more.lua:Kit.far", "candidate"),
        lua("an import that another function has", {{"kit.lua", kKit}, {"other.lua", kOther}},
            "local function take() local Kit = require('kit') return Kit end", "Kit.far()",
            "other.lua:Kit.far", "candidate")));

/// The module returns `d`, and has a `g` beside it.
EdgeCase returned(const char* what, const std::string& body, const std::string& to,
                  const char* expected) {
    return lua(what,
               {{"a.lua", "local d = {}\nd.names = {}\nfunction d.go() end\n"
                          "g = {}\ng.size = 1\nfunction g.go() end\nfunction g.stop() end\n"
                          "return d\n"}},
               "local data = require 'a'", body, "a.lua:" + to, expected);
}

INSTANTIATE_TEST_SUITE_P(
    UnderAnotherName, HandedTables,
    ::testing::Values(
        returned("the table that is returned", "data.go()", "d.go", "certain"),
        returned("no other of the file", "data.go()", "g.go", "none"),
        returned("a field of it", "return data.names", "d.names", "certain"),
        returned("a function that another table has", "data.stop()", "g.stop", "candidate"),
        returned("a field that another one has", "return data.size", "g.size", "candidate")));

/// The module has tables `Kit` and `Row` with a `near()` each, and ends with `end`.
EdgeCase ending(const char* what, const std::string& end, const std::string& to,
                const char* expected, const std::string& head = kTake,
                const std::string& body = "Kit.near()") {
    return lua(what,
               {{"kit.lua", "local Kit, Row = {}, {}\nfunction Kit.near() end\nfunction "
                            "Row.near() end\nfunction Kit.alone() end\nlocal function plain() "
                            "end\n" +
                                end}},
               head, body, "kit.lua:" + to, expected);
}

INSTANTIATE_TEST_SUITE_P(
    OfAModuleThatDoesNotSayWhichTable, HandedTables,
    ::testing::Values(
        ending("none is returned", "", "Kit.near", "candidate"),
        ending("nor another", "", "Row.near", "none"),
        ending("what a function makes of it", "return make(Kit)\n", "Kit.near", "candidate"),
        ending("whatever the variable is called", "return make(Kit)\n", "Kit.alone", "candidate",
               "local kit = require('kit')", "kit.alone()"),
        ending("one of two", "if x then\n  return Kit\nend\nreturn { near = Row.near }\n",
               "Kit.near", "candidate"),
        ending("one that an `if` returns another before",
               "if x then\n  return Row\nend\nreturn Kit\n", "Kit.near", "candidate"),
        ending("or a loop, in an `else`",
               "while x do\n  if y then z = 1 else return make() end\nend\nreturn Kit\n",
               "Kit.near", "candidate"),
        ending("one that an `if` returns as well",
               "if x then\n  return setmetatable(Kit, {})\nend\nreturn Kit\n", "Kit.near",
               "certain"),
        ending("one that an `if` returns nothing before",
               "if x then\n  return\nelseif y then\n  return false\nelse\n  return {}\nend\n"
               "return Kit\n",
               "Kit.near", "certain"),
        ending("and a function of the file returns another",
               "if x then\n  make(function() return Row end)\nend\nreturn Kit\n", "Kit.near",
               "certain"),
        ending("a function of one of two tables",
               "if x then\n  return { plain = go }\nend\nreturn { plain = plain }\n", "plain",
               "candidate", kTake, "Kit.plain()"),
        ending("a table that its variable no longer has", "Kit = make(Kit)\nreturn Kit\n",
               "Kit.near", "candidate"),
        ending("one that it is given again", "Kit = setmetatable(Kit, {})\nreturn Kit\n",
               "Kit.near", "certain"),
        ending("or keeps", "Kit = Kit or {}\nreturn Kit\n", "Kit.near", "certain"),
        ending("one that is replaced where there is one", "Kit = Kit and {}\nreturn Kit\n",
               "Kit.near", "candidate"),
        ending("one that is gone", "Kit = nil\nreturn Kit\n", "Kit.near", "candidate"),
        ending("one that a function lets go of",
               "local function drop() Kit = nil end\nreturn Kit\n", "Kit.near", "certain"),
        ending("a function that the table is given", "return { plain = plain }\n", "plain",
               "certain", kTake, "Kit.plain()"),
        ending("with a metatable", "return setmetatable({ plain = plain }, {})\n", "plain",
               "certain", kTake, "Kit.plain()"),
        ending("by a name of its own", "local Till = { plain = plain }\nreturn Till\n", "plain",
               "certain", kTake, "Kit.plain()"),
        ending("one that a table in it is given", "return { row = { plain = plain } }\n", "plain",
               "candidate", kTake, "Kit.plain()"),
        ending("one that another table is given", "Row.plain = plain\nreturn Kit\n", "plain",
               "candidate", kTake, "Kit.plain()"),
        ending("one that another table of the name is given",
               "local function make()\n  local Kit = {}\n  Kit.plain = plain\n  return Kit\nend\n"
               "return Kit\n",
               "plain", "candidate", kTake, "Kit.plain()"),
        ending("one that it is given later", "Kit.plain = plain\nreturn Kit\n", "plain", "certain",
               kTake, "Kit.plain()"),
        ending("nor beside the name that another is given",
               "Kit.go, Row.plain = plain, nil\nreturn Kit\n", "plain", "candidate", kTake,
               "Kit.plain()"),
        ending("one that a table is given under another name", "Kit.go = plain\nreturn Kit\n",
               "plain", "candidate", kTake, "Kit.plain()"),
        ending("and one that no table has", "return Kit\n", "plain", "candidate", kTake,
               "Kit.plain()"),
        ending("nor where the file calls it", "plain()\nreturn Kit\n", "plain", "candidate", kTake,
               "Kit.plain()")));

const std::string kKitLimit = "local Kit = {}\nlocal LIMIT = 8\n";

INSTANTIATE_TEST_SUITE_P(
    WhatNoTableOfTheModuleDeclares, HandedTables,
    ::testing::Values(lua("a constant that the module keeps",
                          {{"kit.lua", kKitLimit + "return Kit\n"}}, kTake, "return Kit.LIMIT",
                          "kit.lua:LIMIT", "candidate"),
                      lua("one that it hands out",
                          {{"kit.lua", kKitLimit + "return { LIMIT = LIMIT }\n"}}, kTake,
                          "return Kit.LIMIT", "kit.lua:LIMIT", "certain"),
                      lua("a global function, which the table has not",
                          {{"kit.lua", "local Kit = {}\nfunction far() end\nreturn Kit\n"}}, kTake,
                          "Kit.far()", "kit.lua:far", "candidate"),
                      lua("one of a file whose globals are the table",
                          {{"kit.lua", "local _ENV = {}\nfunction far() end\nreturn _ENV\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "certain"),
                      lua("one whose globals another table is, which it returns",
                          {{"kit.lua", "local kit = {}\n_ENV = kit\nfunction far() end\nreturn "
                                       "kit\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "certain"),
                      lua("one that stands above that",
                          {{"kit.lua", "local kit = {}\nfunction far() end\n_ENV = kit\nreturn "
                                       "kit\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "candidate"),
                      lua("one that stands below the next",
                          {{"kit.lua", "local kit = {}\n_ENV = kit\n_ENV = {}\nfunction far() end\n"
                                       "return kit\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "candidate"),
                      lua("one whose globals are a table that it keeps",
                          {{"kit.lua", "local kit = {}\n_ENV = {}\nfunction far() end\nreturn "
                                       "kit\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "candidate"),
                      lua("one of a file that only speaks of it",
                          {{"kit.lua", "-- _ENV = {}\nfunction far() end\nreturn {}\n"}}, kTake,
                          "Kit.far()", "kit.lua:far", "candidate"),
                      lua("one of a file that gives it to a function of its own",
                          {{"kit.lua", "local function run(_ENV) near = 1 end\nfunction far() end\n"
                                       "return {}\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "candidate"),
                      lua("what such a file keeps",
                          {{"kit.lua", "local _ENV = {}\nlocal function far() end\nreturn _ENV\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "candidate"),
                      lua("one of a module as Lua 5.1 has them",
                          {{"kit.lua", "module('kit', package.seeall)\nfunction far() end\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "certain"),
                      lua("one that stands above the call that makes it",
                          {{"kit.lua", "function far() end\nmodule('kit', package.seeall)\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "candidate"),
                      lua("one of such a module that returns another table",
                          {{"kit.lua", "module('kit', package.seeall)\nfunction far() end\n"
                                       "return {}\n"}},
                          kTake, "Kit.far()", "kit.lua:far", "candidate")));

/// The same of Luau, where no file has a global of another one.
EdgeCase luau(const char* what, std::map<std::string, std::string> files, const std::string& head,
              const std::string& to, const char* expected, const std::string& body = "Kit.far()") {
    files.emplace("main.luau", head + "\nlocal function run()\n  " + body + "\nend\n");
    return {what, std::move(files), "main.luau:run", to, expected};
}

const std::string kTakeLuau = "local Kit = require('./kit')";
const std::string kMoreLuau = kTakeLuau + "\nfunction Kit.far() end\nreturn Kit\n";

INSTANTIATE_TEST_SUITE_P(
    Luau, HandedTables,
    ::testing::Values(
        luau("its own", {{"kit.luau", kKit}, {"other.luau", kOther}}, kTakeLuau,
             "kit.luau:Kit.near", "certain", "Kit.near()"),
        luau("another file's table of the name", {{"kit.luau", kKit}, {"other.luau", kOther}},
             kTakeLuau, "other.luau:Kit.far", "candidate"),
        luau("a module that is another one",
             {{"kit.luau", "return require('./pkg/real')\n"}, {"pkg/real.luau", kOther}}, kTakeLuau,
             "pkg/real.luau:Kit.far", "certain"),
        luau("one that is another one by its name",
             {{"kit.luau", "local Real = require('./pkg/real')\nreturn Real\n"},
              {"pkg/real.luau", kOther}},
             kTakeLuau, "pkg/real.luau:Kit.far", "certain"),
        luau("what a third file adds to the module's table, which nothing says has run",
             {{"kit.luau", kKit}, {"more.luau", kMoreLuau}}, kTakeLuau, "more.luau:Kit.far",
             "candidate"),
        luau("what a third file adds that this one requires too",
             {{"kit.luau", kKit}, {"more.luau", kMoreLuau}},
             kTakeLuau + "\nlocal more = require('./more')", "more.luau:Kit.far", "certain"),
        luau("and without a name for it", {{"kit.luau", kKit}, {"more.luau", kMoreLuau}},
             kTakeLuau + "\nrequire('./more')", "more.luau:Kit.far", "certain"),
        luau("no import at all", {{"other.luau", kOther}}, "local x = 1", "other.luau:Kit.far",
             "candidate"),
        luau("a parameter of the name", {{"other.luau", kOther}}, "local function f(Kit) end",
             "other.luau:Kit.far", "candidate")));

INSTANTIATE_TEST_SUITE_P(
    OtherLanguages, HandedTables,
    ::testing::Values(
        EdgeCase{
            "Zig: a module without the function",
            {{"kit.zig", "pub fn near() void {}\n"},
             {"other.zig", "pub const Kit = struct {\n    pub fn far() void {}\n};\n"},
             {"main.zig", "const Kit = @import(\"kit.zig\");\nfn run() void { Kit.far(); }\n"}},
            "main.zig:run",
            "other.zig:Kit.far",
            "candidate"},
        EdgeCase{"Zig: a parameter called as an import is elsewhere",
                 {{"kit.zig", "pub fn near() void {}\n"},
                  {"other.zig", "pub const Kit = struct {\n    pub fn far() void {}\n};\n"},
                  {"main.zig", "const Kit = @import(\"kit.zig\");\n"
                               "fn run(Kit: anytype) void { Kit.far(); }\n"}},
                 "main.zig:run",
                 "other.zig:Kit.far",
                 "candidate"},
        EdgeCase{"GDScript: a class inside another file",
                 {{"other.gd", "class Kit:\n\tstatic func far(): pass\n"},
                  {"main.gd", "func run(Kit):\n\tKit.far()\n"}},
                 "main.gd:run",
                 "other.gd:Kit.far",
                 "candidate"}));

} // namespace
