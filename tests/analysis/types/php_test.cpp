// PHP (plugins/php/plugin.lua `types`): what a property, a parameter and a
// result declare, locals every write agrees on, `$this`, `self` and `static` —
// and what must stay unknown: names written to with two types, in a loop, by
// reference, and whatever a trait or an anonymous class runs on.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

const std::string kStore =
    "<?php\n"
    "class Store {\n"
    "  private static ?Store $one = null;\n"
    "  public function get(string $k): string { return $k; }\n"
    "  public function next(): Store { return $this; }\n"
    "  public function tag(): static { return $this; }\n"
    "  public function twin(): self { return new self(); }\n"
    "  public function fluent() { return $this; }\n"
    "  public static function make(): static { return new static(); }\n"
    "  public static function one(): self { return self::$one; }\n"
    "}\n"
    "class Shelf extends Store {}\n"
    "class Cache { public function get(string $k): string { return $k; } }\n";

/// The type of `needle` in a method of a class with a few members.
std::string in_method(const std::string& body, std::string_view needle, std::size_t shift = 0) {
    const std::string source =
        kStore +
        "class Repo {\n"
        "  public ?Cache $cache = null;\n"
        "  private Store|null $main;\n"
        "  private Store|Cache $either;\n"
        "  private $loose;\n"
        "  public function __construct(private readonly Store $store, Cache $plain) {}\n"
        "  public function find(string $id): ?Store { return $this->store; }\n"
        "  public function spare() { return new Cache(); }\n"
        "  public function all(): iterable { yield new Store(); }\n"
        "  public function lazily() { yield 1; return new Store(); }\n"
        "  public function f(Store $given, $any, bool $c, Store ...$rest) {\n" +
        body + "\n  }\n}\n";
    return test::type_at(test::infer_text("php", source), source, needle, shift);
}

/// The type column extraction stores for the definition `name`.
std::string stored(std::string_view text, std::string_view name) {
    const auto f = test::extract("php", text);
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.str(f.defs.qualified_name[d]) == name) {
            return std::string(f.str(f.defs.type[d]));
        }
    }
    return "<no definition>";
}

TEST(TypesPhp, AMemberHasTheTypeItDeclares) {
    EXPECT_EQ(in_method("$x = $this->cache;", "$x"), "Cache | null");
    EXPECT_EQ(in_method("$x = $this->main;", "$x"), "Store | null");
    EXPECT_EQ(in_method("$x = $this->store;", "$x"), "Store") << "a promoted parameter";
    EXPECT_EQ(in_method("$x = $this->find('a');", "$x"), "Store | null");
    EXPECT_EQ(in_method("$x = $this->find('a')?->next()->next();", "$x"), "Store | null")
        << "the rest of the chain is not read when `find` gives null";
    EXPECT_EQ(in_method("$x = $this?->store;", "$x"), "Store");
    EXPECT_EQ(in_method("$x = $this->spare();", "$x"), "Cache") << "nothing declared";
    EXPECT_EQ(in_method("$x = $this->loose;", "$x"), "<none>");
    EXPECT_EQ(in_method("$x = $this->plain;", "$x"), "<none>") << "a parameter, no member";
    EXPECT_EQ(in_method("$x = $this->$any;", "$x"), "<none>");
    EXPECT_EQ(in_method("$x = $this->lazily();", "$x"), "<none>") << "a Generator";
    EXPECT_EQ(in_method("$x = $this->all();", "$x"), "<none>");
    EXPECT_EQ(in_method("$x = $this->find(...);", "$x"), "<none>") << "a Closure";
}

TEST(TypesPhp, AValueSaysWhatALocalIs) {
    EXPECT_EQ(in_method("$x = $given;", "$x"), "Store");
    EXPECT_EQ(in_method("$x = new Store();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = (new Store())->next();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = clone $given;", "$x"), "Store");
    EXPECT_EQ(in_method("$y = null; $y ?"
                        "?= new Store(); $x = $y;",
                        "$x"),
              "Store | null")
        << "one type for every read of $y, the first write's null among them";
    EXPECT_EQ(in_method("$x = $c ? $given : new Store();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = $given ?: new Store();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = $given ?? throw new Oops();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = match (true) { $c => $given, default => new Store() };", "$x"),
              "Store");
    EXPECT_EQ(in_method("$f = fn (Cache $z) => $z; $x = $f(new Cache());", "$x"), "Cache");
    EXPECT_EQ(in_method("$x = 'a'; $y = 1; $z = true;", "$x"), "string");
    EXPECT_EQ(in_method("$x = $c instanceof Store;", "$x"), "bool");
}

TEST(TypesPhp, AClassIsNamedAndNamesItself) {
    EXPECT_EQ(in_method("$x = Store::one();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = Store::one()->next();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = Store::make();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = $given->tag();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = $given->twin();", "$x"), "Store");
    EXPECT_EQ(in_method("$x = new self($given, $any);", "$x"), "Repo");
    EXPECT_EQ(in_method("$x = new static($given, $any);", "$x"), "Repo");
    EXPECT_EQ(in_method("$x = $this;", "$x"), "Repo");
    EXPECT_EQ(in_method("$x = parent::find('a');", "$x"), "<none>");
    EXPECT_EQ(in_method("$x = new $any();", "$x"), "<none>");
}

TEST(TypesPhp, ANameWrittenToWithTwoTypesHasNone) {
    EXPECT_EQ(in_method("$x = new Store(); $x = new Cache();", "$x"), "<none>");
    EXPECT_EQ(in_method("$given = new Cache(); $x = $given;", "$x"), "<none>") << "a parameter";
    EXPECT_EQ(in_method("$given = $any; $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("$x = $c ? $given : new Cache();", "$x"), "<none>");
    EXPECT_EQ(in_method("$x = $any ?: new Store();", "$x"), "<none>") << "the condition itself";
    EXPECT_EQ(in_method("$x = 0 ?: new Store();", "$x"), "<none>") << "0 is false to `?:`";
    EXPECT_EQ(in_method("$x = '' ?: new Store();", "$x"), "<none>");
    EXPECT_EQ(in_method("$x = 0 ?? new Store();", "$x"), "int") << "and no null to `??`";
    EXPECT_EQ(in_method("$x = $this->either;", "$x"), "Cache | Store");
    EXPECT_EQ(in_method("foreach ($any as $given) {} $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("foreach ($any as $k => $given) {} $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("foreach ($any as [$given]) {} $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("[$a, $given] = $any; $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("list('a' => $given) = $any; $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("$given = &$any; $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("$given .= 'a'; $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("try {} catch (Oops $given) {} $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("global $given; $x = $given;", "$x"), "<none>");
    EXPECT_EQ(in_method("$x = $rest;", "$x"), "<none>") << "an array of them";
}

// An object may be false to `?:`: SimpleXMLElement, and what extends it, is
// when empty. Which classes extend it the rules do not read, so no object is
// proven true and the fallback stays reachable; where both sides agree, the
// type is still theirs (`$given ?: new Store()`).
TEST(TypesPhp, AnObjectNotKnownToBeTrueKeepsTheFallback) {
    const std::string source = kStore + "class Feed extends SimpleXMLElement {}\n"
                                        "class Own extends Store {}\ninterface Shape {}\n"
                                        "function f(SimpleXMLElement $xml, Feed $feed, Own $own,"
                                        " Shape $shape) {\n"
                                        "  $x = $xml ?: new Store();\n"
                                        "  $y = $feed ?: new Store();\n"
                                        "  $w = $shape ?: new Store();\n"
                                        "  $z = $own ?: new Cache();\n}\n";
    const auto types = test::infer_text("php", source);
    EXPECT_EQ(test::type_at(types, source, "$x ="), "<none>");
    EXPECT_EQ(test::type_at(types, source, "$y ="), "<none>");
    EXPECT_EQ(test::type_at(types, source, "$w ="), "<none>");
    EXPECT_EQ(test::type_at(types, source, "$z ="), "<none>") << "Own's bases are not read";
}

TEST(TypesPhp, APropertyAndAMethodMayShareAName) {
    const std::string source = kStore + "class Both {\n"
                                        "  private ?Cache $item = null;\n"
                                        "  function item(): Store { return new Store(); }\n"
                                        "  function f(Far $far) { $x = $this->item;\n"
                                        "    $y = $this->item(); $far->store->get(); } }\n";
    const auto types = test::infer_text("php", source);
    EXPECT_EQ(test::type_at(types, source, "$x ="), "Cache | null");
    EXPECT_EQ(test::type_at(types, source, "$y ="), "Store");
    const auto f = test::extract("php", source);
    bool found = false;
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        found = found || f.str(f.refs.receiver_type[r]) == "Far store";
    }
    EXPECT_TRUE(found) << "a path names the property as it is written";
}

TEST(TypesPhp, AFunctionSeesNoNameAroundIt) {
    const std::string top = kStore + "$s = new Store();\nfunction f() { $x = $s; }\n"
                                     "$g = function () use ($s) { $y = $s; };\n";
    const auto types = test::infer_text("php", top);
    EXPECT_EQ(test::type_at(types, top, "$x"), "<none>");
    EXPECT_EQ(test::type_at(types, top, "$y"), "Store") << "a closure is given it";
}

// A closure's `$s` is its own unless `use` gives it: by value, a copy whose
// writes stay inside; by reference (`&$r`), the variable itself. An arrow
// function sees every name around it.
TEST(TypesPhp, AClosureWritesOnlyWhatItIsGivenByReference) {
    const std::string top = kStore + "$s = new Store();\n"
                                     "$f = function () { $s = new Cache(); $in = $s; };\n"
                                     "$g = function () use ($s) { $s = new Cache(); };\n"
                                     "$h = function () { $w = $s; };\n"
                                     "$x = $s;\n"
                                     "$r = new Store();\n"
                                     "$k = function () use (&$r) { $r = new Cache(); };\n"
                                     "$z = $r;\n"
                                     "$a = fn () => $s;\n$v = $a();\n";
    const auto types = test::infer_text("php", top);
    EXPECT_EQ(test::type_at(types, top, "$x"), "Store");
    EXPECT_EQ(test::type_at(types, top, "$in"), "Cache");
    EXPECT_EQ(test::type_at(types, top, "$w"), "<none>");
    EXPECT_EQ(test::type_at(types, top, "$z"), "<none>") << "written with two types";
    EXPECT_EQ(test::type_at(types, top, "$v"), "Store");
}

TEST(TypesPhp, ATraitAndAnAnonymousClassDoNotKnowTheirSelf) {
    const std::string source = kStore + "trait Named { public function n() { $x = $this;\n"
                                        "  $y = new self(); } }\n"
                                        "class Host { public function f() {\n"
                                        "  return new class { function g() { $z = $this;\n"
                                        "    $w = new self(); } }; } }\n";
    const auto types = test::infer_text("php", source);
    for (const std::string_view name : {"$x", "$y", "$z", "$w"}) {
        EXPECT_EQ(test::type_at(types, source, name), "<none>") << name;
    }
}

TEST(TypesPhp, WhatADefinitionGivesIsStored) {
    EXPECT_EQ(stored(kStore, "Store::next"), "Store");
    EXPECT_EQ(stored(kStore, "Store::tag"), "self") << "whatever it is called on";
    EXPECT_EQ(stored(kStore, "Store::make"), "self");
    EXPECT_EQ(stored(kStore, "Store::fluent"), "self") << "nothing declared";
    EXPECT_EQ(stored(kStore, "Store::twin"), "Store") << "the class that wrote it";
    EXPECT_EQ(
        stored("<?php class R { private ?Store $s; function __construct(public Cache $c) {} }",
               "R::s"),
        "Store");
    EXPECT_EQ(stored("<?php class R { function __construct(public Cache $c) {} }", "R::c"),
              "Cache");
    EXPECT_EQ(stored("<?php trait T { function me(): static { return $this; } }", "T::me"), "");
}

TEST(TypesPhp, AStaticLocalWithoutAValueIsWhatIsWrittenToIt) {
    // Once a crash: the value it does not have was one of those that must agree.
    const std::string text = kStore +
                             "function f() {\n  static $made;\n"
                             "  if (!$made) { $made = new Store(); }\n  return $made;\n}\n";
    // Null before the first call writes it. At the return it is a Store, but a
    // name has one type wherever it is read: the null shows there too.
    EXPECT_EQ(test::type_at(test::infer_text("php", text), text, "$made;\n}"), "Store | null");
    for (const std::string half : {"<?php static $n", "<?php static$n4", "<?php static $n;"}) {
        EXPECT_FALSE(test::infer_text("php", half).types->exhausted()) << half;
    }
}

TEST(TypesPhp, ACallWhoseResultMayBeSelfPassesItsArgumentsOnce) {
    // Each time the call was tried its arguments flowed again, which moved the
    // solver, which tried the call again: a few lines spent the whole budget.
    const std::string text = "<?php\nclass A {\n  function one(string $a) {}\n"
                             "  function two() { $this->one(10); $this->one('x'); }\n}\n";
    const auto in = test::infer_text("php", text);
    EXPECT_FALSE(in.types->exhausted());
    EXPECT_LT(in.types->steps(), 200U);
}

} // namespace
