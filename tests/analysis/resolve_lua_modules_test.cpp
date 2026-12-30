// Lua, Luau: what `require` gives is what the file returns. A function that another file adds to a
// table called the same is one of it where that file has the table from the same module, or where
// the table is a global. Elsewhere, in every language whose files see only what they import, a name
// of another file is a guess.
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
        lua("a table with a metatable",
            {{"kit.lua", "local Kit, Row = {}, {}\nfunction Kit.near() end\n"
                         "function Row.near() end\nreturn setmetatable(Kit, {})\n"}},
            "local kit = require('kit')", "kit.near()", "kit.lua:Kit.near", "certain"),
        lua("what a third file adds to the module's table",
            {{"kit.lua", kKit}, {"more.lua", kTake + "\nfunction Kit.far() end\nreturn Kit\n"}},
            kTake, "Kit.far()", "more.lua:Kit.far", "certain"),
        lua("what one adds to another module's table",
            {{"kit.lua", kKit},
             {"kat.lua", kKit},
             {"more.lua", "local Kit = require('kat')\nfunction Kit.far() end\nreturn Kit\n"}},
            kTake, "Kit.far()", "more.lua:Kit.far", "candidate"),
        lua("and who does not take the module",
            {{"kit.lua", kKit}, {"more.lua", kTake + "\nfunction Kit.far() end\nreturn Kit\n"}},
            "local x = 1", "Kit.far()", "more.lua:Kit.far", "candidate"),
        lua("a function more of a global table",
            {{"kit.lua", "Kit = {}\nfunction Kit.near() end\nreturn Kit\n"},
             {"more.lua", "function Kit.far() end\n"}},
            kTake, "Kit.far()", "more.lua:Kit.far", "certain"),
        lua("of a global table that the module does not return",
            {{"kit.lua", "local M = {}\nfunction M.near() end\nreturn M\n"},
             {"more.lua", "function Kit.far() end\n"}},
            kTake, "Kit.far()", "more.lua:Kit.far", "candidate"),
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

/// The same of Luau, where no file has a global of another one.
EdgeCase luau(const char* what, std::map<std::string, std::string> files, const std::string& head,
              const std::string& to, const char* expected, const std::string& body = "Kit.far()") {
    files.emplace("main.luau", head + "\nlocal function run()\n  " + body + "\nend\n");
    return {what, std::move(files), "main.luau:run", to, expected};
}

const std::string kTakeLuau = "local Kit = require('./kit')";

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
        luau("what a third file adds to the module's table",
             {{"kit.luau", kKit},
              {"more.luau", kTakeLuau + "\nfunction Kit.far() end\nreturn Kit\n"}},
             kTakeLuau, "more.luau:Kit.far", "certain"),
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
