// resolve_reads_test.cpp, for PHP, Kotlin, Swift and Lua.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class MoreReads : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(MoreReads, AreEdgesWhereTheNameIsProvenAndNoneWhereALocalHasIt) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kPhpConf = "<?php\nnamespace Shop;\nconst LIMIT = 10;\nfunction handler() {}\n"
                             "enum Color { case Red; }\n"
                             "class Conf {\n  const TOP = 1;\n  public int $side = 0;\n";

INSTANTIATE_TEST_SUITE_P(
    Php, MoreReads,
    ::testing::Values(
        EdgeCase{"a constant of the namespace",
                 {{"conf.php", kPhpConf + "}\nfunction run() { return LIMIT + 1; }\n"}},
                 "conf.php:Shop\\run",
                 "conf.php:Shop\\LIMIT",
                 "certain"},
        EdgeCase{"another file of the namespace",
                 {{"conf.php", kPhpConf + "}\n"},
                  {"use.php", "<?php\nnamespace Shop;\nfunction run() { return LIMIT; }\n"}},
                 "use.php:Shop\\run",
                 "conf.php:Shop\\LIMIT",
                 "certain"},
        EdgeCase{
            "imported by `use const`",
            {{"conf.php", kPhpConf + "}\n"},
             {"use.php",
              "<?php\nnamespace App;\nuse const Shop\\LIMIT;\nfunction run() { return LIMIT; }\n"}},
            "use.php:App\\run",
            "conf.php:Shop\\LIMIT",
            "certain"},
        EdgeCase{"a global constant, from a namespace",
                 {{"conf.php", "<?php\nconst LIMIT = 10;\n"},
                  {"use.php", "<?php\nnamespace App;\nfunction run() { return LIMIT; }\n"}},
                 "use.php:App\\run",
                 "conf.php:LIMIT",
                 "certain"},
        EdgeCase{"another namespace's is none",
                 {{"conf.php", kPhpConf + "}\n"},
                  {"use.php", "<?php\nnamespace App;\nfunction run() { return LIMIT; }\n"}},
                 "use.php:App\\run",
                 "conf.php:Shop\\LIMIT",
                 "none"},
        EdgeCase{"a class constant",
                 {{"conf.php", kPhpConf + "  function run() { return self::TOP; }\n}\n"}},
                 "conf.php:Shop\\Conf::run",
                 "conf.php:Shop\\Conf::TOP",
                 "certain"},
        EdgeCase{"an enum case",
                 {{"conf.php", kPhpConf + "}\nfunction run() { return Color::Red; }\n"}},
                 "conf.php:Shop\\run",
                 "conf.php:Shop\\Color::Red",
                 "certain"},
        EdgeCase{"a property",
                 {{"conf.php", kPhpConf + "  function run() { return $this->side; }\n}\n"}},
                 "conf.php:Shop\\Conf::run",
                 "conf.php:Shop\\Conf::side",
                 "certain"},
        EdgeCase{"a class made by `new`",
                 {{"conf.php", kPhpConf + "}\nfunction run() { return new Conf(); }\n"}},
                 "conf.php:Shop\\run",
                 "conf.php:Shop\\Conf",
                 "certain"},
        EdgeCase{
            "a class made by `new` in a file that requires it",
            {{"User.php", "<?php\nclass User {}\n"},
             {"use.php", "<?php\nrequire 'User.php';\nfunction run() { return new User(); }\n"}},
            "use.php:run",
            "User.php:User",
            "certain"},
        EdgeCase{"a class of its whole name, made by `new`",
                 {{"conf.php", kPhpConf + "}\n"},
                  {"use.php", "<?php\nfunction run() { return new \\Shop\\Conf(); }\n"}},
                 "use.php:run",
                 "conf.php:Shop\\Conf",
                 "certain"},
        EdgeCase{"a function named by first-class syntax",
                 {{"conf.php", kPhpConf + "}\nfunction run() { return handler(...); }\n"}},
                 "conf.php:Shop\\run",
                 "conf.php:Shop\\handler",
                 "certain"},
        EdgeCase{"a variable is no constant",
                 {{"conf.php", kPhpConf + "}\nfunction run($LIMIT) { return $LIMIT; }\n"}},
                 "conf.php:Shop\\run",
                 "conf.php:Shop\\LIMIT",
                 "none"},
        EdgeCase{"a named argument is none",
                 {{"conf.php", kPhpConf + "}\nfunction run() { return f(LIMIT: 1); }\n"}},
                 "conf.php:Shop\\run",
                 "conf.php:Shop\\LIMIT",
                 "none"}));

const std::string kKtConf = "package shop\nconst val LIMIT = 10\nval table = mapOf<String, Int>()\n"
                            "fun handler() {}\nenum class Color { RED }\n"
                            "class Item(val side: Int) {\n";

INSTANTIATE_TEST_SUITE_P(
    Kotlin, MoreReads,
    ::testing::Values(
        EdgeCase{"a constant of the file",
                 {{"shop/Conf.kt", kKtConf + "}\nfun run() = LIMIT + 1\n"}},
                 "shop/Conf.kt:run",
                 "shop/Conf.kt:LIMIT",
                 "certain"},
        EdgeCase{"another file of the package",
                 {{"shop/Conf.kt", kKtConf + "}\n"},
                  {"shop/Use.kt", "package shop\nfun run() = LIMIT\n"}},
                 "shop/Use.kt:run",
                 "shop/Conf.kt:LIMIT",
                 "certain"},
        EdgeCase{"imported",
                 {{"shop/Conf.kt", kKtConf + "}\n"},
                  {"app/Use.kt", "package app\nimport shop.LIMIT\nfun run() = listOf(LIMIT)\n"}},
                 "app/Use.kt:run",
                 "shop/Conf.kt:LIMIT",
                 "certain"},
        EdgeCase{"a bare property of the class",
                 {{"shop/Conf.kt", kKtConf + "  fun area() = side * side\n}\n"}},
                 "shop/Conf.kt:Item.area",
                 "shop/Conf.kt:Item.side",
                 "certain"},
        EdgeCase{"in a string template",
                 {{"shop/Conf.kt", kKtConf + "}\nfun run() = \"$LIMIT\"\n"}},
                 "shop/Conf.kt:run",
                 "shop/Conf.kt:LIMIT",
                 "certain"},
        EdgeCase{"an enum entry",
                 {{"shop/Conf.kt", kKtConf + "}\nfun run() = Color.RED\n"}},
                 "shop/Conf.kt:run",
                 "shop/Conf.kt:Color.RED",
                 "certain"},
        EdgeCase{"a parameter of the name",
                 {{"shop/Conf.kt", kKtConf + "}\nfun run(LIMIT: Int) = LIMIT\n"}},
                 "shop/Conf.kt:run",
                 "shop/Conf.kt:LIMIT",
                 "none"},
        EdgeCase{
            "a local of the name",
            {{"shop/Conf.kt", kKtConf + "  fun area(): Int { val side = 2; return side }\n}\n"}},
            "shop/Conf.kt:Item.area",
            "shop/Conf.kt:Item.side",
            "none"},
        EdgeCase{"a lambda's parameter",
                 {{"shop/Conf.kt", kKtConf + "}\nfun run() = f { LIMIT -> LIMIT }\n"}},
                 "shop/Conf.kt:run",
                 "shop/Conf.kt:LIMIT",
                 "none"},
        EdgeCase{"an accessor's `field` is no property of the name",
                 {{"shop/Conf.kt", kKtConf + "  var field = 1\n  var top = 2\n"
                                             "    set(value) { field = value }\n}\n"}},
                 "shop/Conf.kt:Item",
                 "shop/Conf.kt:Item.field",
                 "none"},
        EdgeCase{"a named argument is none",
                 {{"shop/Conf.kt", kKtConf + "}\nfun run() = f(LIMIT = 1)\n"}},
                 "shop/Conf.kt:run",
                 "shop/Conf.kt:LIMIT",
                 "none"}));

const std::string kSwiftConf = "let limit = 10\nfunc handler() {}\nenum Color { case red }\n"
                               "struct Item {\n  static let top = 1\n  var side = 0\n";

INSTANTIATE_TEST_SUITE_P(
    Swift, MoreReads,
    ::testing::Values(
        EdgeCase{"a constant of the file",
                 {{"Sources/Shop/Conf.swift",
                   kSwiftConf + "}\nfunc run() -> Int { return limit + 1 }\n"}},
                 "Sources/Shop/Conf.swift:run",
                 "Sources/Shop/Conf.swift:limit",
                 "certain"},
        EdgeCase{"another file of the module",
                 {{"Sources/Shop/Conf.swift", kSwiftConf + "}\n"},
                  {"Sources/Shop/Use.swift", "func run() -> Int { return limit }\n"}},
                 "Sources/Shop/Use.swift:run",
                 "Sources/Shop/Conf.swift:limit",
                 "certain"},
        EdgeCase{
            "a bare property of the type",
            {{"Sources/Shop/Conf.swift", kSwiftConf + "  func area() -> Int { return side }\n}\n"}},
            "Sources/Shop/Conf.swift:Item.area",
            "Sources/Shop/Conf.swift:Item.side",
            "certain"},
        EdgeCase{"a static one",
                 {{"Sources/Shop/Conf.swift",
                   kSwiftConf + "}\nfunc run() -> Int { return Item.top }\n"}},
                 "Sources/Shop/Conf.swift:run",
                 "Sources/Shop/Conf.swift:Item.top",
                 "certain"},
        EdgeCase{"an enum case",
                 {{"Sources/Shop/Conf.swift",
                   kSwiftConf + "}\nfunc run() -> Color { return Color.red }\n"}},
                 "Sources/Shop/Conf.swift:run",
                 "Sources/Shop/Conf.swift:Color.red",
                 "certain"},
        EdgeCase{"a bare name is no case of an enum",
                 {{"Sources/Shop/Event.swift", "enum Color { case red }\nfunc run() { g(red) }\n"}},
                 "Sources/Shop/Event.swift:run",
                 "Sources/Shop/Event.swift:Color.red",
                 "none"},
        EdgeCase{"an enum case made with what it carries",
                 {{"Sources/Shop/Event.swift", "enum Event { case moved(x: Int) }\n"
                                               "func run() { send(Event.moved(x: 1)) }\n"}},
                 "Sources/Shop/Event.swift:run",
                 "Sources/Shop/Event.swift:Event.moved",
                 "certain"},
        EdgeCase{"a member of the type wanted is no constant in view",
                 {{"Sources/Shop/Event.swift",
                   "let red = 1\nenum Color { case red }\nfunc run() -> Color { return .red }\n"}},
                 "Sources/Shop/Event.swift:run",
                 "Sources/Shop/Event.swift:red",
                 "none"},
        EdgeCase{"a member of a variable the grammar takes for an operator",
                 {{"Sources/Shop/Event.swift", "enum Color { case count }\n"
                                               "func run(xs: [Int]) -> Int { let copy = xs\n "
                                               "copy.count(1)\n return copy.count }\n"}},
                 "Sources/Shop/Event.swift:run",
                 "Sources/Shop/Event.swift:Color.count",
                 "none"},
        EdgeCase{
            "an enum case of the type wanted there",
            {{"Sources/Shop/Conf.swift", kSwiftConf + "}\nfunc run() -> Color { return .red }\n"}},
            "Sources/Shop/Conf.swift:run",
            "Sources/Shop/Conf.swift:Color.red",
            "candidate"},
        EdgeCase{
            "a function as a value",
            {{"Sources/Shop/Conf.swift", kSwiftConf + "}\nfunc run() { register(handler) }\n"}},
            "Sources/Shop/Conf.swift:run",
            "Sources/Shop/Conf.swift:handler",
            "certain"},
        EdgeCase{"a parameter of the name",
                 {{"Sources/Shop/Conf.swift",
                   kSwiftConf + "}\nfunc run(limit: Int) -> Int { return limit }\n"}},
                 "Sources/Shop/Conf.swift:run",
                 "Sources/Shop/Conf.swift:limit",
                 "none"},
        EdgeCase{"a local of the name",
                 {{"Sources/Shop/Conf.swift",
                   kSwiftConf + "}\nfunc run() -> Int { let limit = 2\n return limit }\n"}},
                 "Sources/Shop/Conf.swift:run",
                 "Sources/Shop/Conf.swift:limit",
                 "none"},
        EdgeCase{"a closure's parameter",
                 {{"Sources/Shop/Conf.swift",
                   kSwiftConf + "}\nfunc run() { f { limit in g(limit) } }\n"}},
                 "Sources/Shop/Conf.swift:run",
                 "Sources/Shop/Conf.swift:limit",
                 "none"},
        EdgeCase{"an argument's label is none",
                 {{"Sources/Shop/Conf.swift", kSwiftConf + "}\nfunc run() { f(limit: 1) }\n"}},
                 "Sources/Shop/Conf.swift:run",
                 "Sources/Shop/Conf.swift:limit",
                 "none"}));

const std::string kLuaConf = "local LIMIT = 10\nlocal M = {}\nM.top = 1\n"
                             "local function handler() end\n";

INSTANTIATE_TEST_SUITE_P(
    Lua, MoreReads,
    ::testing::Values(
        EdgeCase{"a constant of the file",
                 {{"conf.lua", kLuaConf + "function M.run() return LIMIT + 1 end\nreturn M\n"}},
                 "conf.lua:M.run",
                 "conf.lua:LIMIT",
                 "certain"},
        EdgeCase{"a field of the module's table",
                 {{"conf.lua", kLuaConf + "function M.run() return M.top end\nreturn M\n"}},
                 "conf.lua:M.run",
                 "conf.lua:M.top",
                 "certain"},
        EdgeCase{
            "a function as a value",
            {{"conf.lua", kLuaConf + "function M.run() return pcall(handler) end\nreturn M\n"}},
            "conf.lua:M.run",
            "conf.lua:handler",
            "certain"},
        EdgeCase{"a parameter of the name",
                 {{"conf.lua", kLuaConf + "function M.run(LIMIT) return LIMIT end\nreturn M\n"}},
                 "conf.lua:M.run",
                 "conf.lua:LIMIT",
                 "none"},
        EdgeCase{"a local of the name",
                 {{"conf.lua",
                   kLuaConf + "function M.run() local LIMIT = 2; return LIMIT end\nreturn M\n"}},
                 "conf.lua:M.run",
                 "conf.lua:LIMIT",
                 "none"},
        EdgeCase{"a table's key is none",
                 {{"conf.lua", kLuaConf + "function M.run() return { LIMIT = 1 } end\nreturn M\n"}},
                 "conf.lua:M.run",
                 "conf.lua:LIMIT",
                 "none"},
        EdgeCase{"a loop's variable",
                 {{"conf.lua",
                   kLuaConf +
                       "function M.run(t) for LIMIT in pairs(t) do f(LIMIT) end end\nreturn M\n"}},
                 "conf.lua:M.run",
                 "conf.lua:LIMIT",
                 "none"}));

/// `body` in a function of (d, g), beside the tables `d`, a local of its file, and `g`.
EdgeCase lua(const char* what, const std::string& body, const std::string& to, const char* expected,
             const std::string& parameters = "") {
    return {what,
            {{"a.lua", "local d = {}\nd.names = {}\nfunction d.go() end\n"
                       "g = {}\ng.size = 1\nfunction g.go() end\nreturn d\n"},
             {"b.lua", "local M = {}\nlocal data = require 'a'\nfunction M.run(" + parameters +
                           ")\n  " + body + "\nend\nreturn M\n"}},
            "b.lua:M.run",
            "a.lua:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    LuaTables, MoreReads,
    ::testing::Values(
        lua("a parameter is no table of another file", "d.names = 1", "d.names", "candidate", "d"),
        lua("nor for a call", "g.go()", "g.go", "candidate", "g"),
        lua("nor is a function's local", "local g = f()\n  return g.size", "g.size", "candidate"),
        lua("another file's local table is not in sight", "d.go()", "d.go", "candidate"),
        lua("through require it is", "local d = require 'a'\n  d.go()", "d.go", "certain"),
        lua("under another name, a guess", "data.go()", "d.go", "candidate"),
        lua("so is its only field of a name", "return data.names", "d.names", "candidate"),
        EdgeCase{"its only function of a name is certain",
                 {{"a.lua", "local d = {}\nfunction d.go() end\nreturn d\n"},
                  {"b.lua", "local data = require 'a'\nfunction run() data.go() end\n"}},
                 "b.lua:run",
                 "a.lua:d.go",
                 "certain"},
        lua("a global table is", "g.go()", "g.go", "certain")));

EdgeCase elixir(const char* what, const std::string& body, const std::string& to,
                const char* expected) {
    return {what,
            {{"lib/conf.ex", "defmodule Shop.Conf do\n  @limit 10\n  @limit 20\n"
                             "  def limit, do: 1\n  def size, do: 1\n"
                             "  defmacro using(o) do\n    quote do\n      @quoted unquote(o)\n"
                             "    end\n  end\n  def run, do: " +
                                 body +
                                 "\n  @later 1\n  defmodule Inner do\n"
                                 "    def go, do: @limit\n  end\nend\n"}},
            std::string("lib/conf.ex:Shop.Conf.") + (body == "0" ? "Inner.go" : "run"),
            "lib/conf.ex:Shop.Conf." + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Elixir, MoreReads,
    ::testing::Values(elixir("an attribute set twice, beside a function of its name", "@limit",
                             "limit", "certain"),
                      elixir("one a macro sets in a quote", "@quoted", "using.quoted", "certain"),
                      elixir("a function is no attribute", "@size", "size", "none"),
                      elixir("nor one set below", "@later", "later", "none"),
                      elixir("nor the module's around, in one nested", "0", "limit", "none"),
                      elixir("a function handed on", "Enum.map([], &size/0)", "size", "certain")));

} // namespace
