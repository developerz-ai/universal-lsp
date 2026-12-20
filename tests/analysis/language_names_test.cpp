// What a name means is each language's own rule: cases where another rule
// would give a certain edge that is wrong.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

void expect_no(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

// ---- Elixir

const std::string kRepo = "defmodule Shop.Repo do\n  def get(), do: 1\nend\n";

TEST(ElixirNames, OnlyAliasGivesAShortName) {
    for (const std::string directive : {"import Shop.Repo, only: [get: 0]", "import Shop.Repo",
                                        "require Shop.Repo", "use Shop.Repo"}) {
        SCOPED_TRACE(directive);
        const auto found = edges(
            {{"repo.ex", kRepo},
             {"u.ex", "defmodule U do\n  " + directive + "\n  def go(), do: Repo.get()\nend\n"}});
        expect(found, "u.ex -imports[resolved]-> repo.ex");
        expect_no(found, "calls");
    }
    for (const std::string directive :
         {"alias Shop.Repo", "alias Shop.Repo, warn: false", "alias Shop.{Item, Repo}",
          "require Shop.Repo, as: Repo", "alias Shop.Repo, warn: false, as: Repo"}) {
        SCOPED_TRACE(directive);
        expect(edges({{"repo.ex", kRepo},
                      {"u.ex",
                       "defmodule U do\n  " + directive + "\n  def go(), do: Repo.get()\nend\n"}}),
               "u.ex:U.go -calls[resolved]-> repo.ex:Shop.Repo.get");
    }
}

TEST(ElixirNames, AsReplacesTheShortName) {
    const auto found = edges({{"repo.ex", kRepo},
                              {"u.ex", "defmodule U do\n  alias Shop.Repo, as: Store\n"
                                       "  def one(), do: Repo.get()\n"
                                       "  def two(), do: Store.get()\nend\n"}});
    expect_no(found, "U.one");
    expect(found, "u.ex:U.two -calls[resolved]-> repo.ex:Shop.Repo.get");
}

TEST(ElixirNames, AnAliasEndsWithItsBlock) {
    const Files ended{{"a sibling module", R"(defmodule A do
  alias Shop.Repo
end
defmodule U do
  def go(), do: Repo.get()
end
)"},
                      {"another function", R"(defmodule U do
  def f() do
    alias Shop.Repo
    1
  end
  def go(), do: Repo.get()
end
)"},
                      {"an implementation", R"(defimpl P, for: T do
  alias Shop.Repo
  def f(), do: 1
end
defmodule U do
  def go(), do: Repo.get()
end
)"},
                      {"a test", R"(defmodule U do
  test "x" do
    alias Shop.Repo
  end
  def go(), do: Repo.get()
end
)"},
                      {"a clause", R"(defmodule U do
  def go(x) do
    case x do
      1 ->
        alias Shop.Repo
        2
      _ -> Repo.get()
    end
  end
end
)"}};
    for (const auto& [where, text] : ended) {
        SCOPED_TRACE(where);
        expect_no(edges({{"repo.ex", kRepo}, {"u.ex", text}}), "calls");
    }
    const std::string open = "alias Shop.Repo\ndefmodule U do\n  def go(), do: Repo.get()\nend\n";
    expect(edges({{"repo.ex", kRepo}, {"u.ex", open}}),
           "u.ex:U.go -calls[resolved]-> repo.ex:Shop.Repo.get");
}

TEST(ElixirNames, ANestedModuleIsNamedShortFromWhereItStands) {
    const std::string totals = "  defmodule Totals do\n    def sum(), do: 1\n  end\n";
    const auto found =
        edges({{"o.ex", "defmodule Orders do\n  def early(), do: Totals.sum()\n" + totals +
                            "  def late(), do: Totals.sum()\nend\n"
                            "defmodule Other do\n  def off(), do: Totals.sum()\nend\n"}});
    expect_no(found, "Orders.early");
    expect_no(found, "Other.off");
    expect(found, "o.ex:Orders.late -calls[resolved]-> o.ex:Orders.Totals.sum");
    expect_no(edges({{"o.ex", "defmodule Orders.Totals do\n  def sum(), do: 1\nend\n"
                              "defmodule Orders do\n  def go(), do: Totals.sum()\nend\n"}}),
              "calls"); // named whole, nested in nothing
}

TEST(ElixirNames, TheLastOfAliasAndNestedModuleIsMeant) {
    const std::string other = "defmodule Shop.Totals do\n  def sum(), do: 1\nend\n";
    const std::string totals = "  defmodule Totals do\n    def sum(), do: 1\n  end\n";
    const std::string go = "  def go(), do: Totals.sum()\nend\n";
    expect(edges({{"s.ex", other},
                  {"o.ex", "defmodule Orders do\n  alias Shop.Totals\n" + totals + go}}),
           "o.ex:Orders.go -calls[resolved]-> o.ex:Orders.Totals.sum");
    expect(edges({{"s.ex", other},
                  {"o.ex", "defmodule Orders do\n" + totals + "  alias Shop.Totals\n" + go}}),
           "o.ex:Orders.go -calls[resolved]-> s.ex:Shop.Totals.sum");
}

TEST(ElixirNames, ALineAddedAboveMovesTheEndOfAnAliasToo) {
    const std::string use = "defmodule A do\n  alias Shop.Repo\n  def a(), do: Repo.get()\nend\n"
                            "defmodule B do\n  def b(), do: Repo.get()\nend\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"u.ex", use}});
    test::feed(g, "u.ex", "# note\n" + use);
    g.settle();
    test::feed(g, "repo.ex", kRepo);
    g.settle();
    const auto found = test::reference_edges(g);
    EXPECT_EQ(found, edges({{"repo.ex", kRepo}, {"u.ex", "# note\n" + use}}));
    expect(found, "u.ex:A.a -calls[resolved]-> repo.ex:Shop.Repo.get");
    expect_no(found, "u.ex:B.b");
}

TEST(ElixirNames, AnAliasIsReadThroughTheOnesBeforeIt) {
    const std::string cache = "defmodule Shop.Repo.Cache do\n  def get(), do: 1\nend\n"
                              "defmodule Store.Cache do\n  def get(), do: 1\nend\n";
    const auto found = edges({{"c.ex", cache},
                              {"repo.ex", kRepo},
                              {"u.ex", "defmodule U do\n  alias Shop, as: S\n  alias S.Repo\n"
                                       "  alias Repo.Cache\n  def one(), do: Repo.get()\n"
                                       "  def two(), do: Cache.get()\nend\n"
                                       "defmodule V do\n  alias Shop.Repo, as: Store\n"
                                       "  alias Store.Cache\n  def three(), do: Cache.get()\n"
                                       "end\n"}});
    expect(found, "u.ex:U.one -calls[resolved]-> repo.ex:Shop.Repo.get");
    expect(found, "u.ex:U.two -calls[resolved]-> c.ex:Shop.Repo.Cache.get");
    expect(found, "u.ex:V.three -calls[resolved]-> c.ex:Shop.Repo.Cache.get");
}

TEST(ElixirNames, AnAliasReadThroughAnotherGivesTheFileImportToo) {
    const auto user = [](const char* top) {
        return "defmodule U do\n" + std::string(top) + "  def go(), do: Repo.get()\nend\n";
    };
    const auto whole = edges({{"repo.ex", kRepo}, {"u.ex", user("  alias Shop.Repo\n")}});
    const std::string chain = user("  alias Shop, as: S\n  alias S.Repo\n");
    expect(whole, "u.ex -imports[resolved]-> repo.ex");
    EXPECT_EQ(edges({{"repo.ex", kRepo}, {"u.ex", chain}}), whole);
    // `import` of an aliased name, and the module coming later.
    const std::string imported =
        "defmodule U do\n  alias Shop.Repo\n  import Repo\n  def go(), do: 1\nend\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"u.ex", chain}, {"v.ex", imported}});
    test::feed(g, "repo.ex", kRepo);
    g.settle();
    const auto found = test::reference_edges(g);
    expect(found, "u.ex -imports[resolved]-> repo.ex");
    expect(found, "v.ex -imports[resolved]-> repo.ex");
    g.remove("repo.ex");
    g.settle();
    EXPECT_EQ(test::reference_edges(g), "");
}

TEST(ElixirNames, APrivateFunctionHasNoRemoteCaller) {
    const std::string repo = "defmodule Shop.Repo do\n  def open(), do: secret()\n  def";
    const std::string rest = " secret(), do: 1\nend\n";
    const std::string use = "defmodule U do\n  def go(), do: Shop.Repo.secret()\nend\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"repo.ex", repo + rest}, {"u.ex", use}});
    expect(test::reference_edges(g), "u.ex:U.go -calls[resolved]-> repo.ex:Shop.Repo.secret");
    test::feed(g, "repo.ex", repo + "p" + rest);
    g.settle();
    expect(test::reference_edges(g),
           "repo.ex:Shop.Repo.open -calls[resolved]-> repo.ex:Shop.Repo.secret");
    expect_no(test::reference_edges(g), "U.go");
}

// ---- PHP

TEST(PhpNames, ARelativeNameStaysInItsNamespace) {
    const std::string there =
        "<?php\nnamespace Acme;\nclass Circle { static function make() {} }\n";
    const auto found = [&](const std::string& name) {
        return edges({{"c.php", there},
                      {"u.php", "<?php\nnamespace App;\nfunction go() { new " + name + "(); " +
                                    name + "::make(); }\n"}});
    };
    expect_no(found("Acme\\Circle"), "[resolved]");
    expect_no(found("Acme\\Circle"), "[name_unique]");
    expect(found("\\Acme\\Circle"), "u.php:App::go -instantiates[resolved]-> c.php:Acme::Circle");
    expect(edges({{"c.php", there}, {"u.php", "<?php\nfunction go() { new Acme\\Circle(); }\n"}}),
           "u.php:go -instantiates[resolved]-> c.php:Acme::Circle");
}

TEST(PhpNames, OnlyTheConstantIsTheDirectory) {
    const Files lib{{"lib/helpers.php", "<?php\n"},
                    {"lib/__DIR__helpers.php", "<?php\n"},
                    {"lib/__DIR__/helpers.php", "<?php\n"}};
    const auto required = [&](const std::string& what) {
        auto files = lib;
        files.emplace("lib/use.php", "<?php\nrequire " + what + ";\n");
        return edges(files);
    };
    EXPECT_EQ(required("'__DIR__helpers.php'"),
              "lib/use.php -imports[resolved]-> lib/__DIR__helpers.php\n");
    EXPECT_EQ(required("__DIR__ . '/helpers.php'"),
              "lib/use.php -imports[resolved]-> lib/helpers.php\n");
    EXPECT_EQ(required("\"__DIR__/helpers.php\""),
              "lib/use.php -imports[resolved]-> lib/__DIR__/helpers.php\n");
    EXPECT_EQ(required("__DIR__ == '/helpers.php'"), "") << "a comparison";
    EXPECT_EQ(required("__DIR__ . 'helpers.php'"), "") << "libhelpers.php";
}

TEST(PhpNames, StaticIsTheClassCalled) {
    const auto found = [](const std::string& head, const std::string& make) {
        return edges(
            {{"a.php", "<?php\n" + head + " A {\n  " + make +
                           " function make() {}\n"
                           "  static function run() { static::make(); self::make(); }\n}\n"}});
    };
    const std::string candidate = "a.php:A::run -calls_candidate[heuristic of 1]-> a.php:A::make";
    const std::string certain = "a.php:A::run -calls[resolved]-> a.php:A::make";
    const auto open = found("class", "static");
    expect(open, candidate);
    expect(open, certain); // self::make()
    expect_no(found("final class", "static"), "candidate");
    expect_no(found("enum", "static"), "candidate");
    expect_no(found("class", "final static"), "candidate");
}

TEST(PhpNames, AMethodMadeFinalElsewhereIsKnown) {
    const std::string repo = "<?php\nuse Lib\\Model;\nclass Repo extends Model {\n"
                             "  function save() { static::make(); }\n}\n";
    const std::string head = "<?php\nnamespace Lib;\nclass Model { ";
    const std::string open = head + "static function make() {} }\n";
    const std::string closed = head + "final static function make() {} }\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"Lib\\": "lib/"}}})"},
                   {"lib/Model.php", open},
                   {"r.php", repo}});
    expect(test::reference_edges(g),
           "r.php:Repo::save -calls_candidate[heuristic of 1]-> lib/Model.php:Lib::Model::make");
    test::feed(g, "lib/Model.php", closed);
    g.settle();
    expect(test::reference_edges(g),
           "r.php:Repo::save -calls[resolved]-> lib/Model.php:Lib::Model::make");
}

// ---- Java, Kotlin

TEST(JavaNames, ACaseLabelIsTheSelectorsEnumMember) {
    const auto found =
        edges({{"a/Color.java", "package a;\npublic enum Color { RED, GREEN }\n"},
               {"a/Light.java", "package a;\npublic enum Light { RED, AMBER }\n"},
               {"a/Use.java", "package a;\nclass Use {\n  static final int MAX = 1;\n"
                              "  void k(Color c) { switch (c) { case RED: break; default: } }\n"
                              "  int m(Light c) { return switch (c) { case RED, AMBER -> 1; }; }\n"
                              "  void n() { switch (next()) { case RED: } }\n"
                              "  void o(int i) { switch (i) { case MAX: } } }\n"}});
    expect(found, "a/Use.java:Use.k -reads[resolved]-> a/Color.java:Color.RED");
    expect(found, "a/Use.java:Use.m -reads[resolved]-> a/Light.java:Light.RED");
    expect(found, "a/Use.java:Use.m -reads[resolved]-> a/Light.java:Light.AMBER");
    EXPECT_EQ(found.find("Use.k -reads[resolved]-> a/Light.java"), std::string::npos);
    EXPECT_EQ(found.find("Use.n -reads[resolved]"), std::string::npos) << found;
    EXPECT_EQ(found.find("Use.n -reads[heuristic]->"), std::string::npos) << found;
    expect(found, "a/Use.java:Use.o -reads[resolved]-> a/Use.java:Use.MAX");
}

TEST(JavaNames, ACaseLabelIsAnEnumsOnlyWhenTheSelectorIsOne) {
    const std::string use = "package a;\nclass Use extends Base {\n"
                            "  static final int MAX = 1;\n  Color own;\n"
                            "  void s(java.lang.String s) { switch (s) { case NAME: } }\n"
                            "  void l(int i) { final int MAX = 2; switch (i) { case MAX: } }\n"
                            "  void q(int i) { switch (i) { case Limits.TOP: } }\n"
                            "  void v() { var i = 1; switch (i) { case MAX: } }\n"
                            "  void w() { switch (own) { case RED: } }\n"
                            "  void x(java.lang.Integer i) { switch ((i)) { case MAX: } }\n}\n";
    const auto found =
        edges({{"a/Base.java", "package a;\nclass Base { static final String NAME = \"\"; }\n"},
               {"a/Color.java", "package a;\npublic enum Color { RED, MAX, NAME }\n"},
               {"a/Limits.java", "package a;\nclass Limits { static final int TOP = 9; }\n"},
               {"a/Use.java", use}});
    expect(found, "a/Use.java:Use.s -reads[resolved]-> a/Base.java:Base.NAME");
    for (const std::string from : {"v", "x"}) {
        expect(found, "a/Use.java:Use." + from + " -reads[resolved]-> a/Use.java:Use.MAX");
    }
    expect(found, "a/Use.java:Use.w -reads[resolved]-> a/Color.java:Color.RED");
    expect_no(found, "Use.l -"); // its own MAX
    expect_no(found, "Color.MAX");
    expect_no(found, "Color.NAME");
}

// A pattern binds where its match is proven, as the compiler has it: no further.
TEST(JavaNames, APatternHidesALabelOnlyWhereItMatched) {
    const auto found = edges(
        {{"a/Use.java",
          "package a;\nclass Use {\n  static final int MAX = 1;\n"
          "  void after(Object o, int n) { if (o instanceof String MAX) {} "
          "switch (n) { case MAX: break; } }\n"
          "  void other(Object o, int n) { switch (o) { case String MAX -> {} default -> {} } "
          "switch (n) { case MAX: } }\n"
          "  void inside(Object o, int n) { if (o instanceof String MAX) { "
          "switch (n) { case MAX: } } }\n}\n"}});
    expect(found, "a/Use.java:Use.after -reads[resolved]-> a/Use.java:Use.MAX");
    expect(found, "a/Use.java:Use.other -reads[resolved]-> a/Use.java:Use.MAX");
    expect_no(found, "Use.inside -");
}

TEST(JavaNames, AFactoryOfAClassFromAnotherFileGivesItsType) {
    const Files lib{{"a/Repo.java",
                     "package a;\npublic class Repo { static Repo create() { return null; }\n"
                     "  void find() {} }\n"},
                    {"a/Other.java", "package a;\npublic class Other { void find() {} }\n"}};
    auto files = lib;
    files["a/Use.java"] = "package a;\nclass Use { void h() { var r = Repo.create(); r.find(); }\n"
                          "  void g() { Repo.create().find(); }\n"
                          "  void f() { var r = Missing.create(); r.find(); } }\n";
    const auto found = edges(files);
    expect(found, "a/Use.java:Use.h -calls[resolved]-> a/Repo.java:Repo.find");
    expect(found, "a/Use.java:Use.g -calls[resolved]-> a/Repo.java:Repo.find");
    for (const std::string from : {"g", "h"}) {
        for (const std::string kind : {"calls[resolved]", "calls_candidate[heuristic of 1]",
                                       "calls_candidate[heuristic of 2]"}) {
            std::string edge = "Use.";
            edge.append(from).append(" -").append(kind).append("-> a/Other.java:Other.find");
            expect_no(found, edge);
        }
    }
    EXPECT_EQ(found.find("Use.f -calls[resolved]"), std::string::npos) << found;
}

// The class itself is where a path starts, not one of the members it may have.
TEST(JavaNames, AFactorysChainIsAsLongAsAnyOther) {
    const auto found =
        edges({{"a/Maker.java",
                "package a;\npublic class Maker { static Maker create() { return null; }\n"
                "  Maker a() { return this; } Maker b() { return this; }\n"
                "  Maker c() { return this; } void go() {} }\n"},
               {"a/Other.java", "package a;\npublic class Other { void go() {} }\n"},
               {"a/Use.java",
                "package a;\nclass Use { void f() { Maker.create().a().b().c().go(); } }\n"}});
    expect(found, "a/Use.java:Use.f -calls[resolved]-> a/Maker.java:Maker.go");
}

TEST(JavaNames, APrivateMethodIsNotInherited) {
    const std::string util = "package p;\npublic class Util { public static void g() {} }\n";
    const std::string derived = "package q;\nimport static p.Util.g;\nimport p.Base;\n"
                                "class Derived extends Base { void go() { g(); } }\n";
    const auto found = [&](const std::string& modifier) {
        return edges(
            {{"p/Util.java", util},
             {"p/Base.java", "package p;\npublic class Base { " + modifier + " void g() {} }\n"},
             {"q/Derived.java", derived}});
    };
    for (const std::string hidden : {"private", ""}) { // "": seen in its package alone
        SCOPED_TRACE(hidden);
        expect(found(hidden), "q/Derived.java:Derived.go -calls[resolved]-> p/Util.java:Util.g");
        expect_no(found(hidden), "Base.g");
    }
    for (const std::string seen : {"public", "protected"}) {
        SCOPED_TRACE(seen);
        expect(found(seen), "q/Derived.java:Derived.go -calls[resolved]-> p/Base.java:Base.g");
    }
}

TEST(JavaNames, AnInterfacesDefaultMethodIsInherited) {
    expect(edges({{"p/I.java", "package p;\npublic interface I { default void g() {} }\n"},
                  {"q/D.java",
                   "package q;\nimport p.I;\nclass D implements I { void go() { g(); } }\n"}}),
           "q/D.java:D.go -calls[resolved]-> p/I.java:I.g");
}

TEST(JavaNames, AVariableComponentIsAField) {
    const auto facts = test::extract("java", "record Batch(int size, String... items) {}\n");
    const auto items = test::find_def(facts, "Batch.items");
    ASSERT_NE(items, extract::kNone);
    EXPECT_EQ(facts.defs.kind[items], extract::DefKind::field);
    // An array: `length()` on it is not String's.
    expect_no(
        edges({{"a.java", "class Item { void length() {} }\n"
                          "record Batch(Item... items) { void go() { items.length(); } }\n"}}),
        "calls[");
}

TEST(KotlinNames, APrivateFunctionIsNotInherited) {
    const auto found = [](const std::string& modifier) {
        return edges({{"b.kt", "open class Base { " + modifier + " fun g() {} }\n"},
                      {"d.kt", "class Derived : Base() { fun go() { g() } }\n"}});
    };
    expect_no(found("private"), "calls[resolved]");
    expect(found(""), "d.kt:Derived.go -calls[resolved]-> b.kt:Base.g");
}

TEST(KotlinNames, AnotherObjectsPropertyIsWritten) {
    const auto found = edges({{"s.kt", "class Shape { var label = \"\" }\n"
                                       "fun name(other: Shape) { other.label = \"x\" }\n"}});
    expect(found, "s.kt:name -writes[heuristic]-> s.kt:Shape.label");
}

// ---- C#

TEST(CSharpNames, AParameterHandedToTheBaseIsTheBasesProperty) {
    const auto found = edges({{"a.cs", "record Entity(int Id);\n"
                                       "record Item(int Id, string Name) : Entity(Id) {\n"
                                       "  int Read() { return this.Id + this.Name.Length; }\n}\n"
                                       "class Use { int Go(Item item) { return item.Id; } }\n"}});
    expect_no(found, "Item.Id");
    const auto facts =
        test::extract("csharp", "record Entity(int Id);\n"
                                "record Item(int Id, string Name) : Entity(Id);\n"
                                "record Own(int Id) { public int Id { get; } = Id; }\n");
    EXPECT_NE(test::find_def(facts, "Entity.Id"), extract::kNone);
    EXPECT_EQ(test::find_def(facts, "Item.Id"), extract::kNone);
    EXPECT_NE(test::find_def(facts, "Item.Name"), extract::kNone);
    int own = 0;
    for (const auto q : facts.defs.qualified_name) {
        own += facts.str(q) == "Own.Id";
    }
    EXPECT_EQ(own, 1);
}

TEST(CSharpNames, ABaseSeenWithoutThePropertyLeavesItToTheRecord) {
    // "own", "handed" (the resolver asks the base) or "none".
    const auto property = [](const std::string& base) -> std::string {
        const auto facts = test::extract("csharp", base + "\nrecord Item(int Id) : Base(Id);\n");
        const auto id = test::find_def(facts, "Item.Id");
        if (id == extract::kNone) {
            return "none";
        }
        return (facts.defs.modifiers[id] & extract::modifier::handed) != 0 ? "handed" : "own";
    };
    EXPECT_EQ(property("record Base(int Key);"), "own");
    EXPECT_EQ(property("record Base(int Key) { public int Other { get; } }"), "own");
    for (const std::string has :
         {"record Base(int Id);", "record Base(int Key) { public int Id { get; } }"}) {
        EXPECT_EQ(property(has), "none") << has;
    }
    // Not seen whole here: another file, a base of its own, another part,
    // a record nested out of sight, two of the name.
    for (const std::string unproven :
         {"", "record Base(int Key) : Root(Key);", "partial record Base(int Key);",
          "class Outer { record Base(int Key); }",
          "namespace A { record Base(int Key); }\nnamespace B { record Base(int Key); }"}) {
        EXPECT_EQ(property(unproven), "handed") << unproven;
    }
}

TEST(CSharpNames, AQualifiedGenericTypeKeepsItsQualifier) {
    const auto facts = test::extract(
        "csharp", "class Store : Shop.IStore<Item> { Shop.List<Item> All() {\n"
                  "  return new Shop.List<Item>(); } }\nrecord R(int A) : Shop.Base<Item>(A);\n");
    const auto has = [&](const std::string& name, extract::RefContext context) {
        for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
            if (facts.str(facts.refs.name[i]) == name && facts.refs.context[i] == context &&
                facts.str(facts.refs.receiver[i]) == "Shop") {
                return true;
            }
        }
        return false;
    };
    EXPECT_TRUE(has("IStore", extract::RefContext::inherit));
    EXPECT_TRUE(has("Base", extract::RefContext::inherit));
    EXPECT_TRUE(has("List", extract::RefContext::type));
    EXPECT_TRUE(has("List", extract::RefContext::instantiate));
}

} // namespace
