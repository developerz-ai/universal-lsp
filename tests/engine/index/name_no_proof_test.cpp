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

} // namespace
} // namespace ulsp::test
