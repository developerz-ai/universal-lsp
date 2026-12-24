// What the captures a plugin asks for do (analysis/extract/rules.hpp), each
// with a query of its own added to the language's: skipped regions, grouped
// imports, members written in a function, names every file sees.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using extract::FileFacts;
using Lines = std::vector<std::string>;

/// `language`'s facts of `text` with `query` added to its rules.
FileFacts facts_with(const std::string& language, const std::string& query,
                     const std::string& text) {
    auto spec = test::language(language).spec();
    spec.rules.facts_query += "\n" + query;
    std::vector<parse::LanguageSpec> specs;
    specs.push_back(std::move(spec));
    return test::extract(language, text, parse::LanguageRegistry(std::move(specs)));
}

Lines imports(const FileFacts& f) {
    Lines out;
    for (std::uint32_t i = 0; i < f.imports.size(); ++i) {
        std::string line(f.str(f.imports.spec[i]));
        for (std::uint32_t k = 0; k < f.imports.bound_count[i]; ++k) {
            line +=
                " as " + std::string(f.str(f.imports.bound_names[f.imports.first_bound[i] + k]));
        }
        out.push_back(line);
    }
    return out;
}

struct Source {
    std::string path;
    std::string language;
    std::string query;
    std::string text;
};

std::string edges(const std::vector<Source>& sources) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    for (const auto& s : sources) {
        g.upsert(s.path, resolve::in_memory(std::make_shared<const FileFacts>(
                             facts_with(s.language, s.query, s.text))));
    }
    g.settle();
    return test::reference_edges(g);
}

const std::string kElixirGroup =
    R"((call target: (identifier) @_k (#eq? @_k "alias")
         (arguments (dot left: (alias) @import.prefix
                         right: (tuple (alias) @import.source @import)))))";
const std::string kElixirSpec =
    R"((unary_operator operator: "@" operand: (call target: (identifier) @_a
         (#any-of? @_a "spec" "callback"))) @reference.skip)";
const std::string kPhpGroup =
    R"((namespace_use_declaration (namespace_name) @import.prefix
         body: (namespace_use_group (namespace_use_clause !alias
           (name) @import.source @import.name) @import))
       (namespace_use_declaration (namespace_name) @import.prefix
         body: (namespace_use_group (namespace_use_clause
           (name) @import.source alias: (name) @import.name) @import)))";
const std::string kPhpHere =
    R"((require_once_expression (binary_expression left: (name) @import.prefix @import.name
         (#eq? @import.prefix "__DIR__")
         right: [(string (string_content) @import.source)
                 (encapsed_string (string_content) @import.source)])) @import)";
const std::string kPhpPromoted =
    R"((property_promotion_parameter name: (variable_name (name) @name)) @definition.field.member)";

TEST(CaptureVocabulary, ASkippedRegionUsesNothing) {
    const auto f = facts_with("elixir", kElixirSpec,
                              "defmodule A do\n  @spec get(Item.t()) :: Item.t()\n"
                              "  def get(x), do: load(x)\nend\n");
    Lines names;
    for (const auto name : f.refs.name) {
        names.emplace_back(f.str(name));
    }
    EXPECT_EQ(names, Lines{"load"});
}

TEST(CaptureVocabulary, AGroupsPrefixJoinsEachOfItsSources) {
    EXPECT_EQ(imports(facts_with("elixir", kElixirGroup, "alias Shop.{Item, Pricing}\n")),
              (Lines{"Shop.Item as Item", "Shop.Pricing as Pricing"}));
    EXPECT_EQ(imports(facts_with("php", kPhpGroup,
                                 "<?php\nuse Acme\\Shapes\\{ Circle, Shape as Outline };\n")),
              (Lines{"Acme\\Shapes\\Circle as Circle", "Acme\\Shapes\\Shape as Outline"}));
}

TEST(CaptureVocabulary, APrefixWithNoBraceIsFollowedByItsSource) {
    EXPECT_EQ(imports(facts_with("php", kPhpHere, "<?php\nrequire_once __DIR__ . '/Repo.php';\n")),
              Lines{"__DIR__/Repo.php as __DIR__"});
    const std::string repo = "<?php\nclass Repo {}\n";
    const auto found =
        edges({{"lib/use.php", "php", kPhpHere, "<?php\nrequire_once __DIR__ . '/Repo.php';\n"},
               {"lib/Repo.php", "php", "", repo},
               {"Repo.php", "php", "", repo}});
    EXPECT_EQ(found, "lib/use.php -imports[resolved]-> lib/Repo.php\n");
}

TEST(CaptureVocabulary, ACommentIsNoPartOfAPrefix) {
    EXPECT_EQ(imports(facts_with("php", kPhpHere,
                                 "<?php\nrequire_once __DIR__ . /* { */ '/Repo.php';\n")),
              Lines{"__DIR__/Repo.php as __DIR__"});
    EXPECT_EQ(imports(facts_with("php", kPhpGroup,
                                 "<?php\nuse Acme\\Shapes /* { */ \\ /* x */ { Circle };\n")),
              (Lines{"Acme\\Shapes\\Circle as Circle"}));
}

TEST(CaptureVocabulary, ACaptureThatIsGoneIsRefusedByName) {
    try {
        (void)facts_with("cpp", "(using_declaration (identifier) @import.namespace)", "int a;\n");
        FAIL() << "accepted";
    } catch (const ulsp::core::ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("@import.namespace"), std::string::npos) << e.what();
    }
}

TEST(CaptureVocabulary, AMemberWrittenInAFunctionIsItsClasss) {
    const auto f = facts_with("php", kPhpPromoted,
                              "<?php\nclass Orders {\n  public function __construct(private Repo "
                              "$repo) {}\n  public function run() {}\n}\n");
    const auto repo = test::find_def(f, "Orders::repo");
    ASSERT_NE(repo, extract::kNone);
    EXPECT_EQ(f.str(f.defs.qualified_name[f.defs.parent[repo]]), "Orders");
    ASSERT_EQ(f.refs.size(), 1U);
    EXPECT_EQ(f.str(f.defs.qualified_name[f.refs.enclosing[0]]), "Orders::__construct")
        << "the parameter's type is still the constructor's use";
}

/// `found` has `edge` and no other from the same definition into a class `Other`.
void expect_only(const std::string& found, const std::string& edge) {
    EXPECT_NE(found.find(edge + "\n"), std::string::npos) << found;
    EXPECT_EQ(found.find("Other::"), std::string::npos) << found;
}

TEST(CaptureVocabulary, APromotedPropertyTypesTheClasssField) {
    expect_only(edges({{"a.php", "php", kPhpPromoted,
                        "<?php\nclass Repo { public function find() {} }\n"
                        "class Other { public function find() {} }\n"
                        "class Orders {\n  public function __construct(private Repo $repo) {}\n"
                        "  public function run() { $this->repo->find(); }\n}\n"}}),
                "a.php:Orders::run -calls[resolved]-> a.php:Repo::find");
}

TEST(CaptureVocabulary, ARubyInstanceVariableKeepsItsType) {
    expect_only(edges({{"a.rb", "ruby",
                        "(assignment left: (instance_variable) @name) @definition.field.member",
                        "class Repo\n  def find\n  end\nend\nclass Other\n  def find\n  end\nend\n"
                        "class Orders\n  def initialize\n    @repo = Repo.new\n  end\n"
                        "  def run\n    @repo.find\n  end\nend\n"}}),
                "a.rb:Orders::run -calls[resolved]-> a.rb:Repo::find");
}

TEST(KotlinExtensions, AreOwnedByTheirReceiver) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a/Store.kt", "package a\nclass Store\nclass Cache\n"
                                  "fun Store.tidy(): Store = this\n"
                                  "fun Store.sweep() { tidy() }\n"
                                  "fun Json.str(): String = \"\"\n"
                                  "fun Yaml.str(): String = \"\"\n"
                                  "fun <T> T.same(): T = this\n"
                                  "fun read(json: Json) { json.str() }\n"}});
    const auto found = test::reference_edges(g);
    for (const auto* edge : {
             "a/Store.kt:Store.sweep -calls[resolved]-> a/Store.kt:Store.tidy\n", // bare, on `this`
             "a/Store.kt:read -calls[resolved]-> a/Store.kt:Json.str\n", // a library's type
         }) {
        EXPECT_NE(found.find(edge), std::string::npos) << edge << found;
    }
    EXPECT_EQ(found.find("Yaml.str"), std::string::npos) << found;
    const auto f = test::extract("kotlin", "fun <T> T.same(): T = this\nfun a.b.Store.far() {}\n");
    EXPECT_NE(test::find_def(f, "same"), extract::kNone) << "its receiver may be a parameter";
    EXPECT_NE(test::find_def(f, "far"), extract::kNone);
}

TEST(PhpReceivers, ABareCallIsNeverAMethod) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.php", "<?php\nnamespace A;\nfunction open() {}\n"},
                   {"b.php", "<?php\nnamespace B;\nuse function A\\open;\n"
                             "class Bag { function open() {} function count() {}\n"
                             "  function go() { open(); count([]); } }\n"}});
    const auto found = test::reference_edges(g);
    EXPECT_EQ(found.find("calls[resolved]-> b.php"), std::string::npos)
        << "`count()` is PHP's, not `$this->count()`\n"
        << found;
    EXPECT_NE(found.find("b.php:B\\Bag::go -calls[resolved]-> a.php:A\\open\n"), std::string::npos)
        << found;
}

// Only writes that agree give a name a type (`agreeing_writes`): the one `new`
// among them says nothing once something unknown is written too.
TEST(AgreeingWrites, AnUntypedWriteLeavesTheNameUntyped) {
    const auto edges = [](const std::string& file, const std::string& text) {
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{file, text}});
        return test::reference_edges(g);
    };
    const std::string php = "<?php\nclass Store { function get() {} }\n"
                            "class Cache { function get() {} }\n";
    auto found =
        edges("a.php", php + "function f($any) { $s = new Cache(); $s = $any; $s->get(); }\n");
    EXPECT_EQ(found.find("f -calls["), std::string::npos) << found;
    const std::string ruby = "class Store\n  def get; end\nend\nclass Cache\n  def get; end\nend\n";
    found = edges("a.rb", ruby + "def f(any)\n  s = Cache.new\n  s = any\n  s.get\nend\n");
    EXPECT_EQ(found.find("f -calls["), std::string::npos) << found;
    // A declared type holds whatever is written.
    found = edges("a.php", php + "class P { private Cache $c;\n"
                                 "  function set($any) { $this->c = $any; }\n"
                                 "  function go() { $this->c->get(); } }\n");
    EXPECT_NE(found.find("P::go -calls[resolved]-> a.php:Cache::get"), std::string::npos) << found;
}

// Known bad, and certain: Tier 3 of Python and Lua types a name from the writes
// it can read and passes over the one it cannot. `agreeing_writes` would say
// "unknown" here, and takes a path their `self.x = ...` and `f = lambda` have no
// rules for yet.
TEST(AgreeingWrites, PythonAndLuaStillTypeANameWithAnUntypedWrite) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.py", "class Store:\n    def get(self): ...\nclass Cache:\n"
                            "    def get(self): ...\ndef f(any):\n    s = Cache()\n"
                            "    s = any\n    s.get()\n"},
                   {"b.lua", "local Cache = {}\nCache.__index = Cache\n"
                             "function Cache.new() return setmetatable({}, Cache) end\n"
                             "function Cache:get() end\n"
                             "local function f(any)\n  local s = Cache.new()\n  s = any\n"
                             "  s:get()\nend\n"}});
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("a.py:f -calls[resolved]-> a.py:Cache.get"), std::string::npos) << found;
    EXPECT_NE(found.find("b.lua:f -calls[resolved]-> b.lua:Cache.get"), std::string::npos) << found;
}

TEST(PhpReceivers, ATypedPropertyTypesThisArrow) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.php", "<?php\nclass Repo { public function find() {} }\n"
                             "class Other { public function find() {} }\n"
                             "class Orders {\n  private Repo $repo;\n"
                             "  public function run() { $this->repo->find(); }\n}\n"}});
    expect_only(test::reference_edges(g), "a.php:Orders::run -calls[resolved]-> a.php:Repo::find");
}

TEST(CaptureVocabulary, TheFirstMemberOfANameIsTheDefinition) {
    const auto f =
        facts_with("ruby", "(assignment left: (instance_variable) @name) @definition.field.member",
                   "class Circle\n  def initialize\n    @radius = 1\n  end\n"
                   "  def grow\n    @radius = 2\n  end\nend\n"
                   "class Square\n  def initialize\n    @radius = 3\n  end\nend\n");
    Lines fields;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.defs.kind[d] == extract::DefKind::field) {
            fields.push_back(std::string(f.str(f.defs.qualified_name[d])) + " line " +
                             std::to_string(f.defs.range[d].start_line));
        }
    }
    EXPECT_EQ(fields, (Lines{"Circle::@radius line 2", "Square::@radius line 10"}));
}

// A definition that holds only up to a statement of the file: before it and beside others.
TEST(CaptureVocabulary, ADefinitionUntilAStatementIsNoneAfterIt) {
    const std::string declares =
        R"((expression_statement (call_expression function: (identifier) @_f (#eq? @_f "declare")
             arguments: (arguments (string (string_fragment) @name)))) @definition.constant.until
           ((expression_statement (call_expression function: (identifier) @_f)) @definition.until
             (#eq? @_f "stop")))";
    const auto names = [&](const std::string& text) {
        const auto f = facts_with("javascript", declares, text);
        Lines out;
        for (const auto name : f.defs.name) {
            out.emplace_back(f.str(name));
        }
        return out;
    };
    EXPECT_EQ(names("declare('A');\ndeclare('B');\n"), (Lines{"A", "B"}));
    EXPECT_EQ(names("declare('A');\nstop();\ndeclare('B');\nstop();\nconst C = 1;\n"),
              (Lines{"A", "C"}));
}

// The names come before what says whether they are imports or definitions: `require` a
// parameter is no loader, and what it loads by no string has no spec.
TEST(CaptureVocabulary, NamesTakenFromAnObjectAreWhatItsValueSays) {
    for (const std::string language : {"javascript", "typescript", "tsx"}) {
        const auto f =
            test::extract(language, "const { a, b: c } = require('./x'), { d } = load();\n"
                                    "let [e] = pair;\nconst { p } = require(path);\n"
                                    "function g(require) { const { h } = require('./y'); }\n"
                                    "function i() { const { j } = require('./z'); }\n");
        Lines defs;
        for (const auto name : f.defs.name) {
            defs.emplace_back(f.str(name));
        }
        EXPECT_EQ(defs, (Lines{"d", "e", "g", "i"})) << language;
        EXPECT_EQ(imports(f), (Lines{"./x as a as c", "./z as j"})) << language;
    }
}

TEST(CaptureVocabulary, ADeclaredGlobalIsSeenByEveryFile) {
    const std::string global = R"((ambient_declaration "global" (statement_block) @scope.global))";
    const std::string env = "export {}\nimport './x'\ndeclare global { interface Env { a: 1 } }\n"
                            "interface Own { a: 1 }\n";
    const auto found = edges({{"env.ts", "typescript", global, env},
                              {"use.ts", "typescript", "",
                               "export function on(e: Env) {}\nexport function off(o: Own) {}\n"}});
    EXPECT_NE(found.find("use.ts:on -references[name_unique]-> env.ts:"), std::string::npos)
        << found;
    EXPECT_EQ(found.find("use.ts:off"), std::string::npos) << found;
}

TEST(ElixirModules, AreNamedWholeThroughAliasesAndNesting) {
    const std::string repo = "defmodule Shop.Repo do\n  def get(x), do: x\nend\n"
                             "defmodule Shop.Store do\n  def count(x), do: x\nend\n"
                             "defmodule Shop.Item do\n  defstruct [:id]\nend\n";
    const std::string string = "defmodule Shop.Orders.String do\n  def upcase(x), do: x\nend\n";
    const std::string orders = "defmodule Shop.Orders do\n  alias Shop.{Repo, Item}\n"
                               "  alias Shop.Store, as: Stock\n"
                               "  defmodule Totals do\n    def sum(x), do: x\n  end\n"
                               "  def one(x), do: Repo.get(x)\n  def two(x), do: Stock.count(x)\n"
                               "  def three(x), do: Totals.sum(x)\n"
                               "  def four(x), do: String.upcase(x)\n"
                               "  def five(), do: %Item{id: 1}\n"
                               "  def six(x), do: Shop.Repo.get(x)\nend\n";
    const std::string as =
        R"((call target: (identifier) @_k (#eq? @_k "alias") (arguments . (alias) @import.source
             (keywords (pair value: (alias) @import.name)))) @import)";
    const auto found = edges({{"repo.ex", "elixir", "", repo},
                              {"string.ex", "elixir", "", string},
                              {"orders.ex", "elixir", kElixirGroup + as, orders}});
    const auto certain = [&](const std::string& from, const std::string& to) {
        return found.find("orders.ex:Shop.Orders." + from + "[resolved]-> " + to + "\n") !=
               std::string::npos;
    };
    EXPECT_TRUE(certain("one -calls", "repo.ex:Shop.Repo.get")) << found;
    EXPECT_TRUE(certain("two -calls", "repo.ex:Shop.Store.count")) << found;
    EXPECT_TRUE(certain("three -calls", "orders.ex:Shop.Orders.Totals.sum")) << found;
    EXPECT_EQ(found.find("Shop.Orders.four"), std::string::npos)
        << "String is Elixir's own: " << found;
    EXPECT_TRUE(certain("five -references", "repo.ex:Shop.Item")) << found;
    EXPECT_TRUE(certain("six -calls", "repo.ex:Shop.Repo.get")) << found;
    EXPECT_NE(found.find("orders.ex -imports[resolved]-> repo.ex\n"), std::string::npos) << found;
}

TEST(ElixirModules, AModuleArrivingLaterIsFound) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    const std::string orders = "defmodule Shop.Orders do\n  alias Shop.Repo\n"
                               "  def one(x), do: Repo.get(x)\nend\n";
    const std::string repo = "defmodule Shop.Repo do\n  def get(x), do: x\nend\n";
    test::load(g, {{"lib/orders.ex", orders}});
    EXPECT_EQ(test::reference_edges(g), "");
    test::feed(g, "lib/data.ex", repo);
    g.settle();
    graph::CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(fresh, {{"lib/data.ex", repo}, {"lib/orders.ex", orders}});
    EXPECT_EQ(test::reference_edges(g), test::reference_edges(fresh));
    EXPECT_NE(test::reference_edges(g).find("calls[resolved]-> lib/data.ex:Shop.Repo.get"),
              std::string::npos);
}

TEST(PhpReceivers, StaticAndParentAreTheClassAndItsBase) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.php", "<?php\nclass Model {\n  static function make() {}\n"
                             "  function save() {}\n}\nclass Repo extends Model {\n"
                             "  function save() { parent::save(); static::make(); }\n}\n"
                             "class Other { static function make() {} function save() {} }\n"}});
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("a.php:Repo::save -calls_candidate[heuristic of 1]-> a.php:Model::make\n"),
              std::string::npos)
        << found;
    EXPECT_NE(found.find("a.php:Repo::save -calls[resolved]-> a.php:Model::save\n"),
              std::string::npos)
        << found;
    EXPECT_EQ(found.find("Other"), std::string::npos) << found;
}

} // namespace
