// Places that use a symbol and were taken for something else's on evidence that is no proof: the
// scope a definition stands in, the directory of a file, an import that is called as a variable is.
// "None found" is what an agent deletes on, so what nobody proves is told of as a use that may be.
#include "name_uses_fixture.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

struct Case {
    std::string what;
    Files files;
    std::string symbol;
    std::string place;
};

class NameNoProof : public NameUses {
protected:
    /// Whether an answer about the symbol tells of the place.
    bool tells(const Case& each) {
        load(each.files);
        return found(each.symbol).contains(each.place);
    }

    void all_told(const std::vector<Case>& cases) {
        for (const Case& each : cases) {
            EXPECT_TRUE(tells(each)) << each.what << ": " << each.symbol << " at " << each.place;
        }
    }

    void none_told(const std::vector<Case>& cases) {
        for (const Case& each : cases) {
            EXPECT_FALSE(tells(each)) << each.what << ": " << each.symbol << " at " << each.place;
        }
    }
};

const std::string kQuote = "defmodule Shop.Desk do\n  defmacro __using__(_opts) do\n"
                           "    quote do\n      unquote(helpers())\n"
                           "      def open_direct(name), do: {:ok, name}\n    end\n  end\n\n"
                           "  defp helpers do\n    quote do\n"
                           "      def open_helper(name), do: {:ok, name}\n"
                           "      def map(all), do: all\n    end\n  end\nend\n";
const std::string kFront = "defmodule Shop.Front do\n  use Shop.Desk\nend\n";

// The module that says `use Shop.Desk` has them, by its own name.
TEST_F(NameNoProof, WhatAQuoteOfElixirDefinesIsOfWhoeverUsesTheMacro) {
    const auto street = [](const std::string& call) {
        return Files{{"lib/shop/desk.ex", kQuote},
                     {"lib/shop/front.ex", kFront},
                     {"lib/shop/street.ex", "defmodule Shop.Street do\n  alias Shop.Front, as: F\n"
                                            "  def walk(desk, all) do\n    " +
                                                call + "\n  end\nend\n"}};
    };
    const std::string at = "lib/shop/street.ex:4";
    all_told({{"by a macro", street("Shop.Front.open_direct(1)"), "open_direct", at},
              {"by a function of one", street("Shop.Front.open_helper(1)"), "open_helper", at},
              {"by an alias", street("F.open_helper(1)"), "open_helper", at},
              {"of a value", street("desk.open_helper(1)"), "open_helper", at},
              {"of what a call gives", street("pick(desk).open_helper(1)"), "open_helper", at}});
    none_told({{"another's module", street("Enum.map(all)"), "map", at},
               {"the key of a struct", street("desk.open_helper"), "open_helper", at}});
}

// The statement defines it for all once it has run.
TEST_F(NameNoProof, WhatAFunctionDefinesMayBeSeenOutsideIt) {
    all_told(
        {{"perl",
          {{"a.pl", "sub outer {\n  sub open_it { return 1 }\n}\n"},
           {"b.pl", "require \"./a.pl\";\nopen_it();\n"}},
          "open_it",
          "b.pl:2"},
         {"bash",
          {{"a.sh", "outer() {\n  open_it() { echo 1; }\n}\n"},
           {"b.sh", ". ./a.sh\nouter\nopen_it\n"}},
          "open_it",
          "b.sh:3"},
         {"cmake",
          {{"a.cmake", "function(outer)\n  function(open_it n)\n  endfunction()\nendfunction()\n"},
           {"CMakeLists.txt", "include(a.cmake)\nouter()\nopen_it(1)\n"}},
          "open_it",
          "CMakeLists.txt:3"},
         {"clojure",
          {{"src/a.clj", "(ns a)\n(defn outer []\n  (defn open-it [n] n))\n"},
           {"src/b.clj", "(ns b (:require [a :refer :all]))\n(open-it 1)\n"}},
          "open-it",
          "src/b.clj:2"},
         {"lua",
          {{"a.lua", "function outer()\n  function open_it(n) return n end\nend\n"},
           {"b.lua", "require(\"a\")\nouter()\nopen_it(1)\n"}},
          "open_it",
          "b.lua:3"},
         {"a type of Zig's",
          {{"src/a.zig", "pub fn List(comptime T: type) type {\n    return struct {\n"
                         "        pub const Item = struct { v: T };\n    };\n}\n"},
           {"src/b.zig", "const a = @import(\"a.zig\");\nconst I = a.List(u8).Item;\n"}},
          "Item",
          "src/b.zig:2"}});
    none_told({{"lua's local",
                {{"a.lua", "function outer()\n  local function open_it(n) return n end\n"
                           "  return open_it(1)\nend\n"},
                 {"b.lua", "require(\"a\")\nopen_it(1)\n"}},
                "open_it",
                "b.lua:2"},
               {"python",
                {{"a.py", "def outer():\n    def open_it(n):\n        return n\n"
                          "    return open_it(1)\n"},
                 {"b.py", "import a\nopen_it(1)\n"}},
                "open_it",
                "b.py:2"}});
}

/// A file of `package`, below `directory`.
std::pair<std::string, std::string> jvm(const std::string& directory, const std::string& language,
                                        const std::string& file, const std::string& package,
                                        const std::string& code) {
    const std::string end = language == "java" ? ";\n\n" : "\n\n";
    const std::string extension = language == "kotlin" ? "kt" : language;
    return {"src/" + directory + "/" + language + "/" + file + "." + extension,
            "package " + package + end + code + "\n"};
}

// `src/main` and `src/test` are of one package, and code sees all of its own bare.
TEST_F(NameNoProof, ADirectoryIsNoPackage) {
    const auto use = [](const std::string& language, const std::string& code,
                        const std::string& package = "shop") {
        const std::string coin = language == "java" ? "public class Coin {}" : "class Coin";
        const auto test = jvm("test", language, "desk/Use", package, code);
        return Case{
            code, {jvm("main", language, "Coin", "shop", coin), test}, "Coin", test.first + ":3"};
    };
    all_told({use("kotlin", "val k = load(Coin::class)"),
              use("kotlin", "@With(Coin::class)\nclass T"),
              use("scala", "object T { val k = load(classOf[Coin]) }"),
              use("scala", "object T { def f(all: List[Coin]) = 1 }"),
              use("scala", "object T { def f(x: Any) = x match { case _: Coin => 1 } }"),
              // `package shop` and `package desk` below it are written so too.
              use("scala", "object T { val k = load(classOf[Coin]) }", "shop.desk"),
              use("java", "@With(Coin.class) class T {}")});
    none_told({use("kotlin", "val k = load(Coin::class)", "mall"),
               use("scala", "object T { val k = load(classOf[Coin]) }", "shopping")});
    // One directory may have files of several, and then an import says which is meant.
    none_told({{"beside it",
                {{"a.kt", "package shop\n\nclass Coin\n"},
                 {"b.kt", "package mall\n\nval k = load(Coin::class)\n"}},
                "Coin",
                "b.kt:3"}});
}

// Whoever inherits from a type sees those in it bare, wherever it is.
TEST_F(NameNoProof, ATypeInABaseIsOfNoPackage) {
    all_told({{"scala",
               {jvm("main", "scala", "Till", "shop", "class Till { class Coin }"),
                jvm("main", "scala", "mall/Use", "mall",
                    "class Desk extends shop.Till { val k = classOf[Coin] }")},
               "Coin",
               "src/main/scala/mall/Use.scala:3"}});
    none_told({{"no relative",
                {jvm("main", "scala", "Till", "shop", "class Till { class Coin }"),
                 jvm("main", "scala", "mall/Use", "mall", "class Desk { val k = classOf[Coin] }")},
                "Coin",
                "src/main/scala/mall/Use.scala:3"}});
}

/// `one` 40 times, each `#` its number: with a method of one name, more than a guess has
/// candidates, so no edge tells of a call.
std::string forty(const std::string& one) {
    std::string out;
    for (int i = 0; i < 40; ++i) {
        for (const char c : one) {
            out += c == '#' ? std::to_string(i) : std::string(1, c);
        }
    }
    return out;
}

const std::string kPyDesks = forty("class Desk#:\n    def dock(self): return 1\n");
const std::string kTsDesks = forty("export class Desk# { dock() { return 1 } }\n");
const std::string kGoDesks =
    "package desk\n" + forty("type Desk# struct{}\nfunc (d *Desk#) Dock() int { return 1 }\n");
const std::string kTill = "pub struct Till;\nimpl Till { pub fn cash(&self) -> u32 { 1 } }\n";

Case python(const std::string& what, const std::string& code, int line) {
    return {what,
            {{"desk.py", kPyDesks}, {"user.py", "import queue\n" + code}},
            "Desk3.dock",
            "user.py:" + std::to_string(line)};
}

Case script(const std::string& what, const std::string& code) {
    return {what,
            {{"package.json", "{}"},
             {"desk.ts", kTsDesks},
             {"user.ts", "import path from 'path'\n" + code + "\n"}},
            "Desk3.dock",
            "user.ts:2"};
}

Case go(const std::string& what, const std::string& code) {
    return {
        what,
        {{"go.mod", "module shop\ngo 1.22\n"},
         {"desk/desk.go", kGoDesks},
         {"user/user.go", "package user\nimport \"net/url\"\nvar _ = url.Parse\n" + code + "\n"}},
        "Desk3.Dock",
        "user/user.go:4"};
}

Case rust(const std::string& what, const std::string& code) {
    return {what,
            {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
             {"src/lib.rs", kTill},
             {"tests/t.rs", "use std::io;\n" + code + "\n"}},
            "Till::cash",
            "tests/t.rs:2"};
}

// `io` is a value here, whatever `use std::io` brings in.
TEST_F(NameNoProof, AVariableIsNotTheModuleThatIsCalledSo) {
    all_told(
        {rust("a parameter", "fn f(io: impl X) -> io::Result<()> { io.cash(); Ok(()) }"),
         rust("a variable in a macro", "fn f() { let io = open(); assert_eq!(io.cash(), 0); }"),
         python("a parameter", "def send(queue):\n    return queue.dock()\n", 3),
         python("a target of with",
                "def send():\n    with pick() as queue:\n        queue.dock()\n", 4),
         python("one of a comprehension",
                "def send(all):\n    return [queue.dock() for queue in all]\n", 3),
         python("bound again", "queue = pick(queue)\nqueue.dock()\n", 3),
         script("a parameter", "export function send(path) { return path.dock() }"),
         script("one that may not be", "export function send(path) { return path?.dock() }"),
         script("what it has", "export function send(path) { return path.box.dock() }"),
         go("a variable", "func send() int { url := pick(); return url.Dock() }")});
}

TEST_F(NameNoProof, TheModuleItselfHasNoMethodOfOurs) {
    none_told({rust("a path", "fn f() { let io = open(); io::cash(); }"),
               python("the module", "def send():\n    return queue.dock()\n", 3),
               python("one that may not be there", "if old:\n    queue = None\nqueue.dock()\n", 4),
               script("the module", "export function send() { return path.dock() }"),
               script("below it", "export const send = () => path.posix.dock()"),
               go("the variable that is not yet",
                  "func send() { url, err := url.Dock(); use(url, err) }")});
}

// `till` is what somebody called a value, not the type that is called so and has its own `cash`.
TEST_F(NameNoProof, AVariableIsNotTheTypeThatIsCalledSo) {
    const std::string header = "struct till { int cash; };\nstruct box { int cash; };\n";
    const auto c = [&](const std::string& what, const std::string& code) {
        return Case{what,
                    {{"till.h", header}, {"till.c", "#include \"till.h\"\n" + code + "\n"}},
                    "box::cash",
                    "till.c:2"};
    };
    const std::string classes = "class till:\n    def cash(self): return 1\n"
                                "class box:\n    def cash(self): return 1\n";
    const auto py = [&](const std::string& what, const std::string& code) {
        return Case{what,
                    {{"till.py", classes}, {"use.py", "from till import till\n" + code + "\n"}},
                    "box.cash",
                    "use.py:2"};
    };
    all_told({c("a macro's variable", "int f(void) { EACH(till) { g(till->cash); } return 0; }"),
              c("a field", "int f(struct far *a) { return a->till->cash; }"),
              py("a parameter", "def f(till): return till.cash()"),
              py("a field", "def f(a): return a.till.cash()")});
    none_told({py("the class", "till.cash"),
               {"a path",
                {{"till.hpp", "struct till { static int cash(); };\n"
                              "struct box { static int cash(); };\n"},
                 {"use.cpp", "#include \"till.hpp\"\nint f() { return till::cash(); }\n"}},
                "box::cash",
                "use.cpp:2"}});
}

// What a macro makes of the names it is given its rules say, and no tree.
TEST_F(NameNoProof, AMacroMayCallAMemberItIsGivenBare) {
    const auto c = [](const std::string& what, const std::string& code) {
        return Case{what,
                    {{"till.h", "struct till { int cash; };\nint twice(int n);\n"},
                     {"till.c", "#include \"till.h\"\n" + code + "\n"}},
                    "cash",
                    "till.c:2"};
    };
    const auto cpp = [](const std::string& what, const std::string& code) {
        return Case{what,
                    {{"till.hpp", "class Till { public: virtual int cash(); };\n"},
                     {"till.cpp", "#include \"till.hpp\"\n" + code + "\n"}},
                    "Till::cash",
                    "till.cpp:2"};
    };
    all_told(
        {rust("a call", "starts_as!(cash(0));"),
         rust("in a method", "impl Desk { fn f(&self) { check!(desk, cash, 1); } }"),
         rust("a macro in a macro", "all! { one => { check!(cash) } }"),
         c("a field", "int f(struct till *t) { return FIELD(t, cash); }"),
         {"a macro that is called as a function of another language is",
          {{"till.h", "struct till { int cash; };\n"},
           {"till.c", "#include \"till.h\"\nint f(struct till *t) { return FIELD(t, cash); }\n"},
           {"kit.py", "def FIELD(row, name):\n    return row\n"}},
          "cash",
          "till.c:2"},
         cpp("a mock's method", "void f(Mock& mock) { EXPECT_CALL(mock, cash()); }"),
         cpp("a name", "void f() { BIND_METHOD(Till, cash); }")});
    none_told({rust("a variable", "fn f() { let cash = 1; assert_eq!(cash, 1); }"),
               c("what a function is given", "int f(void) { return twice(cash); }"),
               c("a variable", "int f(int cash) { return FIELD(1, cash); }")});
}

// `private val limit` in the head of a Kotlin class is a parameter as well, which every file may
// name.
TEST_F(NameNoProof, AParameterIsAsOpenAsItsConstructor) {
    const auto use = [](const std::string& what, const std::string& code) {
        return Case{
            what,
            {{"till.kt", "package shop\n\ndata class Till(private val limit: Int, val n: Int) {\n"
                         "  private val spare = 1\n}\n"},
             {"mall.kt", "package mall\n\nimport shop.Till\n\n" + code + "\n"}},
            "Till.limit",
            "mall.kt:5"};
    };
    all_told({use("a constructor", "fun open() = Till(limit = 5, n = 6)"),
              use("a copy", "fun open(till: Till) = till.copy(limit = 5)")});
    none_told({use("a function's", "fun open() = pay(limit = 5)")});
}

// "No word is before it, so it is no member" holds where a language always writes one.
TEST_F(NameNoProof, AFieldMayBeWrittenBareInItsLanguage) {
    all_told({{"a function of Haskell",
               {{"A.hs", "module A where\ndata Till = Till { cash :: Int }\n"},
                {"B.hs", "module B where\nimport A\nf t = cash t + 1\n"}},
               "cash",
               "B.hs:3"},
              {"a selection of GraphQL",
               {{"s.graphql", "type Till {\n  cash: Int\n}\n"},
                {"q.graphql", "query Q {\n  till { cash }\n}\n"}},
               "Till.cash",
               "q.graphql:2"},
              {"a column",
               {{"s.sql", "CREATE TABLE till (\n  cash int\n);\n"},
                {"q.sql", "SELECT cash FROM till;\n"}},
               "cash",
               "q.sql:1"},
              {"a pattern of OCaml",
               {{"a.ml", "type till = { cash : int }\n"}, {"b.ml", "let f { cash; _ } = 1\n"}},
               "cash",
               "b.ml:1"},
              {"a script of Godot that is built on the other",
               {{"till.gd", "extends Node\nvar cash = 1\n"},
                {"b.gd", "extends \"res://till.gd\"\nfunc f():\n\tprint(cash)\n"}},
               "cash",
               "b.gd:3"},
              {"using static of C#",
               {{"Till.cs",
                 "namespace Shop;\npublic static class Till { public static int Cash() => 1; }\n"},
                {"Program.cs", "using static Shop.Till;\nSystem.Console.WriteLine(Cash());\n"}},
               "Till.Cash",
               "Program.cs:2"}});
    none_told(
        {{"python",
          {{"a.py", "class Till:\n    def cash(self): return 1\n"}, {"b.py", "print(cash)\n"}},
          "Till.cash",
          "b.py:1"},
         {"javascript",
          {{"package.json", "{}"},
           {"a.js", "class Till { cash() { return 1 } }\n"},
           {"b.js", "export const f = (cash) => [...cash];\n"}},
          "Till.cash",
          "b.js:1"}});
}

// `t` is nobody's variable where the language's plugin says of none that it is one.
TEST_F(NameNoProof, AVariableNobodyTellsOfIsNotTheLanguagesOwn) {
    const auto julia = [](const std::string& what, const std::string& code) {
        return Case{what,
                    {{"a.jl", "struct Till\n  cash::Int\nend\n"}, {"b.jl", code + "\n"}},
                    "Till.cash",
                    "b.jl:1"};
    };
    all_told({julia("a parameter", "f(t) = t.cash"), julia("a global", "x = till.cash")});
    none_told({julia("a module", "x = Base.cash")});
}

// Neither `x..cash()` nor `.cash` has the word before the dot that `x.cash()` has.
TEST_F(NameNoProof, ADotMayStandBehindNoReceiver) {
    const auto dart = [](const std::string& what, const std::string& code) {
        return Case{what,
                    {{"pubspec.yaml", "name: shop\n"},
                     {"lib/a.dart", "class Till { int cash() => 1; }\n"},
                     {"lib/b.dart", "import 'a.dart';\n" + code + "\n"}},
                    "Till.cash",
                    "lib/b.dart:2"};
    };
    all_told(
        {dart("a cascade", "void f(x) { x..cash(); }"),
         dart("one beside a method of the name",
              "class Q { int cash() => 2; void f(x) { x..cash(); } }"),
         {"an accessor of Elm",
          {{"A.elm", "module A exposing (..)\ntype alias Till = { cash : Int }\n"},
           {"B.elm", "module B exposing (..)\nimport A exposing (..)\nf ts = List.map .cash ts\n"}},
          "cash",
          "B.elm:3"}});
    none_told({dart("a spread", "f(cash) => [...cash];")});
}

} // namespace
} // namespace ulsp::test
