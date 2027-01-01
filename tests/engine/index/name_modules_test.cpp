// A module whose name is a path, and that code calls by a part of it: Elixir's `Braces` below
// `alias Shop.Desk.{Braces, Till}`, `Desk.Braces` below `alias Shop.Desk`. A search for
// `Shop.Desk.Braces` finds neither, and "none found" is what an agent deletes on.
#include "engine/index/callers.hpp"
#include "name_uses_fixture.hpp"

#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

struct Module {
    std::string what;
    std::string code; // from line 2 on
    Lines lines;
};

class NameModules : public NameUses {
protected:
    /// What the answers tell of: the places of the name, and where who uses it by an edge writes
    /// another one.
    Lines told_of(const std::string& spec) const {
        auto out = found(spec);
        for (const auto& site : indexer::alias_sites(*snap_, node(spec))) {
            out.insert(at(site.file, site.line));
        }
        return out;
    }

    /// `desk` defines the module, `street.ex` has the code.
    void each_of(const std::string& desk, const std::vector<Module>& cases) {
        for (const Module& each : cases) {
            load({{"lib/desk.ex", desk},
                  {"lib/web.ex", "defmodule Shop.Web do\n  defmacro __using__(_) do\n    quote do\n"
                                 "      import Shop.Helpers\n    end\n  end\nend\n"},
                  {"lib/street.ex", "defmodule Shop.Street do\n" + each.code + "end\n"}});
            EXPECT_EQ(told_of("Shop.Desk.Braces"), each.lines) << each.what;
        }
    }

    const std::string whole_ = "defmodule Shop.Desk.Braces do\n  defstruct [:cash]\n"
                               "  def open(x), do: x\nend\n";
    const std::string nested_ = "defmodule Shop.Desk do\n  defmodule Braces do\n"
                                "    def open(x), do: x\n  end\nend\n";
};

TEST_F(NameModules, AModuleOfElixirIsCalledByAPartOfItsName) {
    const std::string second = "lib/street.ex:2";
    const std::string third = "lib/street.ex:3";
    each_of(
        whole_,
        {{"one of several",
          "  alias Shop.Desk.{Braces, Till}\n  def b, do: Braces.open(1)\n",
          {second, third}},
         {"behind its parent", "  alias Shop.Desk\n  def b, do: Desk.Braces.open(1)\n", {third}},
         {"behind another name of that",
          "  alias Shop.Desk, as: D\n  def b, do: D.Braces.open(1)\n",
          {third}},
         {"one of several behind its parent",
          "  alias Shop.Desk\n  alias Desk.{Braces, Till}\n",
          {third}},
         {"alone", "  alias Shop.Desk.Braces\n  def b, do: Braces.open(1)\n", {second, third}},
         {"from the root of all modules",
          "  alias Elixir.Shop.Desk.Braces\n  def b, do: Braces.open(1)\n",
          {second, third}},
         {"one of several from there",
          "  alias Elixir.Shop.Desk.{Braces, Till}\n  def b, do: Braces.open(1)\n",
          {second, third}},
         {"behind its parent from there",
          "  alias Elixir.Shop.Desk\n  def b, do: Desk.Braces.open(1)\n",
          {third}},
         {"by a name of its own",
          "  alias Shop.Desk.Braces, as: Clip\n  def b, do: Clip.open(1)\n",
          {second, third}}});
}

// A type of a @spec, a list and a route have no edge, nor does a name that is bound twice.
TEST_F(NameModules, WhatNoEdgeTellsIsUnexplained) {
    const std::string second = "lib/street.ex:2";
    const std::string third = "lib/street.ex:3";
    each_of(whole_,
            {{"a type", "  alias Shop.Desk\n  @spec b(Desk.Braces.t()) :: any\n", {third}},
             {"an item", "  alias Shop.Desk\n  def b, do: [Desk.Braces]\n", {third}},
             {"a route",
              "  scope \"/\", Shop.Desk do\n    get \"/x\", Braces, :open\n  end\n",
              {third}},
             {"a route below another",
              "  resources \"/d\", Door, alias: Shop.Desk do\n    get \"/x\", Braces, :open\n"
              "  end\n",
              {third}},
             {"a name in two lines", "  def b, do: [Shop.Desk.\n    Braces]\n", {third}},
             {"one of two, which the last may hide",
              "  alias Shop.Desk.Braces\n  def b(x) do\n    if x do\n"
              "      alias Shop.Mall.Braces\n    else\n      [Braces]\n    end\n  end\n",
              {second, "lib/street.ex:7"}}});
}

TEST_F(NameModules, AnotherModuleOfElixirIsNotCalledSo) {
    each_of(whole_,
            {{"another parent", "  alias Shop.Mall\n  def b, do: Mall.Braces.open(1)\n", {}},
             {"another's", "  alias Shop.Mall.{Braces}\n  def b, do: Braces.open(1)\n", {}},
             {"the last of two",
              "  alias Shop.Desk.Braces\n  alias Shop.Mall.Braces\n  def b, do: [Braces]\n",
              {"lib/street.ex:2"}},
             {"a name given", "  alias Shop.Mall, as: Braces\n  def b, do: Braces.open(1)\n", {}},
             {"nobody gives it one", "  def b, do: Braces.open(1)\n", {}},
             {"nor does the language", "  use GenServer\n  def b, do: Braces.open(1)\n", {}},
             {"nor a macro that has none", "  use Shop.Web\n  def b, do: Braces.open(1)\n", {}},
             {"another scope of a router",
              "  scope \"/\", Shop.Mall do\n    get \"/x\", Braces, :open\n  end\n",
              {}},
             {"a route that no scope is put before",
              "  scope \"/\", Shop.Desk do\n    get \"/x\", Braces, :open, alias: false\n  end\n",
              {}},
             {"one below it", "  alias Shop.Desk\n  def b, do: Desk.Braces.Row.open(1)\n", {}},
             {"no code",
              "  alias Shop.Desk.Braces\n  # Braces\n  def b, do: {\"Braces\", :Braces, 1}\n",
              {"lib/street.ex:2"}}});
}

// Who runs a macro of ours has the names that its `quote` binds.
TEST_F(NameModules, AMacroMayBindTheName) {
    const auto told = [&](const std::string& alias, const std::string& code) {
        load({{"lib/desk.ex", whole_},
              {"lib/web.ex", "defmodule Shop.Web do\n  defmacro __using__(_) do\n    quote do\n"
                             "      " +
                                 alias + "\n    end\n  end\nend\n"},
              {"lib/street.ex", "defmodule Shop.Street do\n" + code + "end\n"}});
        return unexplained("Shop.Desk.Braces");
    };
    const Lines street{"lib/street.ex:3"};
    EXPECT_EQ(told("alias Shop.Desk.Braces", "  use Shop.Web\n  def b, do: Braces.open(1)\n"),
              street);
    EXPECT_EQ(told("alias Shop.Desk, as: D", "  use Shop.Web\n  def b, do: D.Braces.open(1)\n"),
              street);
    EXPECT_EQ(told("alias Shop.Desk.Braces", "  use GenServer\n  def b, do: Braces.open(1)\n"),
              Lines{});
    EXPECT_EQ(told("alias Shop.Mall.Braces", "  use Shop.Web\n  def b, do: Braces.open(1)\n"),
              Lines{});
}

// The key of a struct and a module that is handed on have an edge, which is told already.
TEST_F(NameModules, WhatAnEdgeTellsIsNoOpenPlace) {
    for (const std::string use : {"%Desk.Braces{cash: 1}", "run(Desk.Braces)"}) {
        load({{"lib/desk.ex", whole_},
              {"lib/street.ex",
               "defmodule Shop.Street do\n  alias Shop.Desk\n  def b, do: " + use + "\nend\n"}});
        EXPECT_EQ(unexplained("Shop.Desk.Braces"), Lines{}) << use;
        EXPECT_EQ(told_of("Shop.Desk.Braces"), Lines{"lib/street.ex:3"}) << use;
    }
}

TEST_F(NameModules, SoIsAModuleInsideAnother) {
    each_of(nested_, {{"whole", "  def b, do: Shop.Desk.Braces.open(1)\n", {"lib/street.ex:2"}},
                      {"behind its parent",
                       "  alias Shop.Desk\n  def b, do: Desk.Braces.open(1)\n",
                       {"lib/street.ex:3"}},
                      {"another's", "  alias Shop.Mall\n  def b, do: Mall.Braces.open(1)\n", {}}});
}

// A page has the aliases of the module that renders it, and does not say which that is.
TEST_F(NameModules, APageHasTheAliasesOfItsModule) {
    const std::string page = "<Braces.open />\n<p>Braces</p>\n<Mall.Braces.open />\n";
    const auto told = [&](const std::string& alias) {
        load({{"lib/desk.ex", whole_},
              {"lib/page.ex", "defmodule Shop.Page do\n  " + alias + "\nend\n"},
              {"lib/page.html.heex", page}});
        return unexplained("Shop.Desk.Braces");
    };
    EXPECT_EQ(told("alias Shop.Desk.Braces"), Lines{"lib/page.html.heex:1"});
    EXPECT_EQ(told("alias Shop.Mall.Braces"), Lines{});
}

// Clojure's prefix list, OCaml's module of a file, and a package of Protobuf from beside it.
TEST_F(NameModules, OtherLanguagesCutANameToo) {
    const auto clojure = [](const std::string& required) {
        return Files{{"src/shop/desk/braces.clj", "(ns shop.desk.braces)\n(defn open-it [] 1)\n"},
                     {"src/b.clj", "(ns b\n  (:require " + required + "))\n(def braces 1)\n"}};
    };
    const auto proto = [](const std::string& type) {
        return Files{{"a.proto", "syntax = \"proto3\";\npackage shop.desk;\n"
                                 "message Till { int32 cash = 1; }\n"},
                     {"b.proto", "syntax = \"proto3\";\npackage shop;\nimport \"a.proto\";\n"
                                 "message B { " +
                                     type + " t = 1; }\n"}};
    };
    const auto ocaml = [](const std::string& code) {
        return Files{{"desk.ml", "module Till = struct let cash = 1 end\n"},
                     {"b.ml", "let f () = " + code + "\n"}};
    };

    struct Case {
        Files files;
        std::string symbol;
        Lines lines;
    };

    const std::vector<Case> cases{
        {clojure("[shop.desk [braces :as br] till]"), "shop.desk.braces", {"src/b.clj:2"}},
        {clojure("[shop.desk till braces]"), "shop.desk.braces", {"src/b.clj:2"}},
        {clojure("[shop.mall [braces :as br]]"), "shop.desk.braces", {}},
        {proto("desk.Till"), "a.proto:Till", {"b.proto:4"}},
        {proto("mall.Till"), "a.proto:Till", {}},
        {ocaml("Desk.Till.cash"), "desk.ml:Till", {"b.ml:1"}},
        {ocaml("List.Till.cash"), "desk.ml:Till", {}}};
    for (const Case& each : cases) {
        load(each.files);
        EXPECT_EQ(found(each.symbol), each.lines) << each.files.back().second;
    }
}

// `Desk\Till` below `use Shop\Desk`, `Desk.Till` inside `namespace Shop`: what it leads to is
// another symbol, so no edge says that the namespace is used.
TEST_F(NameModules, ANamespaceIsNamedByItsEnd) {
    struct Case {
        Files files;
        std::string symbol;
        std::string line;
        std::string comment;
    };

    const std::vector<Case> cases{
        {{{"composer.json", "{}"},
          {"a.php", "<?php\nnamespace Shop\\Desk;\nclass Till { static function open() {} }\n"},
          {"b.php", "<?php\nnamespace Web;\nuse Shop\\Desk;\n// a Desk\\Till\n"
                    "function go() { return Desk\\Till::open(); }\n"}},
         "Shop\\Desk",
         "b.php:5",
         "b.php:4"},
        {{{"a.cs", "namespace Shop.Desk {\n  public class Till {\n"
                   "    public static int Open() { return 1; }\n  }\n}\n"},
          {"b.cs", "namespace Shop {\n  // a Desk.Till\n  class Use {\n"
                   "    int Go() { return Desk.Till.Open(); }\n  }\n}\n"}},
         "Shop.Desk",
         "b.cs:4",
         "b.cs:2"},
        {{{"build.sbt", ""},
          {"a.scala", "package shop.Desk\n\nobject Till {\n  def open: Int = 1\n}\n"},
          {"b.scala", "package web\n\nimport shop.Desk\n\nobject Use {\n  // a Desk.Till\n"
                      "  def go: Int = Desk.Till.open\n}\n"}},
         "shop.Desk",
         "b.scala:7",
         "b.scala:6"}};
    for (const Case& each : cases) {
        load(each.files);
        const auto lines = found(each.symbol);
        EXPECT_TRUE(lines.contains(each.line)) << each.symbol;
        EXPECT_FALSE(lines.contains(each.comment)) << each.symbol;
    }
}

// C# takes blanks around a dot, and PHP the name of a class or a namespace in any case.
TEST_F(NameModules, ANamespaceIsNamedByItsEndHoweverThatIsWritten) {
    load({{"a.cs", "namespace Shop.Desk {\n  public class Till {\n"
                   "    public static int Open() { return 1; }\n  }\n}\n"},
          {"b.cs", "namespace Shop {\n  // a Desk . Till\n  class Use {\n"
                   "    int Go() { return Desk . Till.Open(); }\n"
                   "    int Far() { return Desk\n      .Till.Open(); }\n  }\n}\n"}});
    const auto blanks = found("Shop.Desk");
    EXPECT_TRUE(blanks.contains("b.cs:4"));
    EXPECT_TRUE(blanks.contains("b.cs:5"));
    EXPECT_FALSE(blanks.contains("b.cs:2"));
    load({{"composer.json", "{}"},
          {"a.php", "<?php\nnamespace Shop\\Desk;\nclass Till { static function open() {} }\n"},
          {"low.php",
           "<?php\nnamespace Shop\\Desk\\Low;\nclass Box { static function open() {} }\n"},
          {"b.php", "<?php\nnamespace Web;\nuse Shop\\Desk;\n// a Desk\\till\n"
                    "function go() { return Desk\\till::open(); }\n"
                    "function low() { return Desk\\low\\Box::open(); }\n"
                    "function far() { return Desk\\None::open(); }\n"}});
    const auto cases = found("Shop\\Desk");
    EXPECT_TRUE(cases.contains("b.php:5"));
    EXPECT_TRUE(cases.contains("b.php:6"));
    EXPECT_FALSE(cases.contains("b.php:4"));
    EXPECT_FALSE(cases.contains("b.php:7")) << "it has none";
}

// These hold the last part as the name, and have told both spellings all along.
TEST_F(NameModules, WhatIsNamedByItsLastPartIsFoundInBothSpellings) {
    const std::string php =
        "<?php\nnamespace Shop\\Desk;\nclass Braces { static function open() {} }\n";
    const std::string scala = "package shop.desk\nobject Braces { def open = 1 }\n";
    const auto rust = [](const std::string& street) {
        return Files{{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
                     {"src/lib.rs", "pub mod desk;\npub mod street;\n"},
                     {"src/desk/mod.rs", "pub mod braces;\npub mod till;\n"},
                     {"src/desk/braces.rs", "pub fn open() {}\n"},
                     {"src/desk/till.rs", "pub fn open() {}\n"},
                     {"src/street.rs", street}};
    };

    struct Case {
        Files files;
        std::string symbol;
        std::string line;
    };

    const std::vector<Case> cases{
        {{{"composer.json", "{}"},
          {"a.php", php},
          {"b.php", "<?php\nnamespace Shop;\nuse Shop\\Desk\\{Braces, Till};\nBraces::open();\n"}},
         "Braces",
         "b.php:4"},
        {{{"composer.json", "{}"},
          {"a.php", php},
          {"b.php", "<?php\nnamespace Shop;\nuse Shop\\Desk;\nDesk\\Braces::open();\n"}},
         "Braces",
         "b.php:4"},
        {rust("use crate::desk::{braces, till};\nfn b() { braces::open(); till::open(); }\n"),
         "src/desk/mod.rs:braces", "src/street.rs:2"},
        {rust("use crate::desk;\nfn b() { desk::braces::open(); }\n"), "src/desk/mod.rs:braces",
         "src/street.rs:2"},
        {{{"build.sbt", ""},
          {"a.scala", scala},
          {"b.scala", "package mall\nimport shop.desk.{Braces, Till}\n"
                      "object B { def b = Braces.open }\n"}},
         "Braces",
         "b.scala:3"},
        {{{"build.sbt", ""},
          {"a.scala", scala},
          {"b.scala", "package mall\nimport shop.desk\nobject B { def b = desk.Braces.open }\n"}},
         "Braces",
         "b.scala:3"}};
    for (const Case& each : cases) {
        load(each.files);
        EXPECT_TRUE(found(each.symbol).contains(each.line)) << each.files.back().second;
    }
}

} // namespace
} // namespace ulsp::test
