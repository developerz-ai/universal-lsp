// What a name, a constructor or a missing value must not be taken for: each
// test is a program whose certain answer was once the wrong one, in every
// language the shape exists in.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

std::string at(std::string_view language, const std::string& text, std::string_view needle) {
    return test::type_at(test::infer_text(language, text), text, needle);
}

/// The type the receiver of the call `needle` has in the extracted facts.
std::string receiver_of(std::string_view language, const std::string& text,
                        std::string_view called) {
    const auto f = test::extract(language, text);
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        if (f.str(f.refs.name[r]) == called && f.refs.receiver[r].length != 0) {
            return std::string(f.str(f.refs.receiver_type[r]));
        }
    }
    return "<no such call>";
}

TEST(TypesNames, AMethodNamedLikeOneThatNeverReturnsMayReturn) {
    const auto held = [](const std::string& more) {
        return at("ruby",
                  "class Store\nend\nclass A\n" + more +
                      "  def f(bad)\n    return fail(1) if bad\n    Store.new\n  end\n"
                      "  def g\n    held = f(1)\n  end\nend\n",
                  "held =");
    };
    EXPECT_EQ(held(""), "Store");
    EXPECT_EQ(held("  def fail(x) = x\n"), "<none>");
}

// ---- constructors ----------------------------------------------------------

TEST(TypesConstructors, AClassWithItsOwnNewGivesWhatThatReturns) {
    const std::string classes = "class Cache\nend\n"
                                "class Repo\n  def self.new = Cache.new\n"
                                "  def self.make = new\nend\n"
                                "class Sub < Repo\nend\n"
                                "class Own < Repo\n  def self.new = 1\nend\n"
                                "class Odd\n  def self.new(x) = x\nend\n";
    EXPECT_EQ(at("ruby", classes + "x = Repo.new()\n", "x ="), "Cache");
    EXPECT_EQ(at("ruby", classes + "x = Repo.make\n", "x ="), "Cache") << "a bare `new`";
    EXPECT_EQ(at("ruby", classes + "x = Sub.new\n", "x ="), "Cache") << "inherited";
    EXPECT_EQ(at("ruby", classes + "x = Own.new\n", "x ="), "Integer");
    EXPECT_EQ(at("ruby", "class Far < Shop::Base\nend\nx = Far.new\n", "x ="), "Far")
        << "its base is another file's";
    EXPECT_EQ(at("ruby", classes + "x = Odd.new(2)\n", "x ="), "<none>");
}

TEST(TypesConstructors, AFunctionNamedLikeAClassMayBeTheOneCalled) {
    const std::string kotlin = "class Cache\nclass Store(x: Int) { fun open(): Store = this }\n"
                               "fun Store(): Cache = Cache()\n"
                               "class Made private constructor() {\n"
                               "  companion object { operator fun invoke(): Cache = Cache() }\n}\n"
                               "class Plain\n"
                               "fun f(s: Store) { val x = Store()\n val y = Made()\n"
                               " val z = Plain()\n val w = s.open() }\n";
    EXPECT_EQ(at("kotlin", kotlin, "x ="), "<none>");
    EXPECT_EQ(at("kotlin", kotlin, "y ="), "<none>");
    EXPECT_EQ(at("kotlin", kotlin, "z ="), "Plain");
    EXPECT_EQ(at("kotlin", kotlin, "w ="), "Store") << "the type is still the class";
    const std::string ts = "interface Store { a: number }\nclass Cache { b = 1; }\n"
                           "function Store(): Cache { return new Cache(); }\nconst x = Store();\n";
    EXPECT_NE(at("typescript", ts, "x ="), "Store");
}

TEST(TypesConstructors, AMetaclassMayMakeAnything) {
    const std::string text = "class Cache: pass\n"
                             "class Meta(type):\n    def __call__(cls):\n        return Cache()\n"
                             "class A(metaclass=Meta): pass\nclass B(A): pass\nclass C: pass\n"
                             "x = A()\ny = B()\nz = C()\n";
    EXPECT_EQ(at("python", text, "x ="), "<none>");
    EXPECT_EQ(at("python", text, "y ="), "<none>");
    EXPECT_EQ(at("python", text, "z ="), "C");
}

// ---- a class's name written to ---------------------------------------------

TEST(TypesConstants, AClassWrittenToAfterwardsIsNoLongerThatClass) {
    const std::string two = "class Repo\nend\nclass Cache\nend\n";
    EXPECT_EQ(at("ruby", two + "x = Repo.new\n", "x ="), "Repo");
    EXPECT_EQ(at("ruby", two + "Repo = Cache\nx = Repo.new\n", "x ="), "<none>");
    EXPECT_EQ(at("ruby", two + "x = Repo.new\nRepo = Cache\n", "x ="), "<none>")
        << "a method may run before or after";
    EXPECT_EQ(at("ruby", two + "Again = Repo\nx = Again.new\n", "x ="), "Repo");
    EXPECT_EQ(at("ruby",
                 two + "module Shop\n  Repo = Cache\n  def self.f = Repo.new\nend\n"
                       "x = Shop.f\n",
                 "x ="),
              "Cache")
        << "the nearest one, not the class outside";
    EXPECT_EQ(at("ruby",
                 two + "module Shop\n  Repo = Cache\nend\nmodule Shop\n"
                       "  def self.f = Repo.new\nend\nx = Shop.f\n",
                 "x ="),
              "Cache")
        << "also where the module is opened again";
    const std::string python = "class Repo: pass\nclass Cache: pass\n";
    EXPECT_EQ(at("python", python + "x = Repo()\n", "x ="), "Repo");
    EXPECT_EQ(at("python", python + "Repo = Cache\nx = Repo()\n", "x ="), "<none>");
    EXPECT_EQ(at("python", python + "def f():\n    return Repo()\nRepo = Cache\nx = f()\n", "x ="),
              "<none>");
    EXPECT_EQ(at("python", python + "for Repo in []: pass\nx = Repo()\n", "x ="), "<none>");
    EXPECT_EQ(at("python",
                 python + "def f():\n    return Repo()\nfor Repo in []: pass\n"
                          "x = f()\n",
                 "x ="),
              "<none>");
    EXPECT_EQ(at("python", python + "class Repo: pass\nx = Repo()\n", "x ="), "Repo")
        << "one name, one class to this engine";
}

// ---- null ------------------------------------------------------------------

TEST(TypesNull, AHoverSaysWhatMayBeNull) {
    const std::string php = "<?php\nclass Shelf { public ?Shelf $next = null;\n"
                            "  function find(): ?Shelf { return null; }\n"
                            "  function f(Shelf $s) { $x = $this->find(); $y = $x ?? $s;\n"
                            "    $z = $x ?: $s; $w = $x->find(); $v = $this->next; } }\n";
    EXPECT_EQ(at("php", php, "find(): ?"), "() -> Shelf | null");
    EXPECT_EQ(at("php", php, "$x ="), "Shelf | null");
    EXPECT_EQ(at("php", php, "$y ="), "Shelf") << "`??` gives the left side when it is not null";
    EXPECT_EQ(at("php", php, "$z ="), "Shelf");
    EXPECT_EQ(at("php", php, "$w ="), "Shelf | null") << "a call looks through it";
    EXPECT_EQ(at("php", php, "$v ="), "Shelf | null");
    const std::string kotlin = "class Shelf { fun find(): Shelf? = null\n"
                               "  fun f(s: Shelf) { val x = this.find()\n val y = x ?: s\n"
                               "    val z = x!!\n val w = s as? Shelf } }\n";
    EXPECT_EQ(at("kotlin", kotlin, "find(): S"), "() -> Shelf?");
    EXPECT_EQ(at("kotlin", kotlin, "x ="), "Shelf?");
    EXPECT_EQ(at("kotlin", kotlin, "y ="), "Shelf");
    EXPECT_EQ(at("kotlin", kotlin, "z ="), "Shelf");
    EXPECT_EQ(at("kotlin", kotlin, "w ="), "Shelf?");
    const std::string csharp = "class Shelf { Shelf? Find() => null; void F(Shelf s, object o) {\n"
                               "  var x = this.Find(); var y = x ?? s; var z = x!;\n"
                               "  var w = o as Shelf; int? n = 1; } }\n";
    EXPECT_EQ(at("csharp", csharp, "Find() =>"), "() => Shelf?");
    EXPECT_EQ(at("csharp", csharp, "x ="), "Shelf?");
    EXPECT_EQ(at("csharp", csharp, "y ="), "Shelf");
    EXPECT_EQ(at("csharp", csharp, "z ="), "Shelf");
    EXPECT_EQ(at("csharp", csharp, "w ="), "Shelf?");
    EXPECT_EQ(at("csharp", csharp, "n ="), "int?");
    const std::string ts = "class Shelf { find(): Shelf | undefined { return undefined; } }\n"
                           "const a = new Shelf().find();\nconst b = a!;\n";
    EXPECT_EQ(at("typescript", ts, "a ="), "Shelf | undefined");
    EXPECT_EQ(at("typescript", ts, "b ="), "Shelf");
}

TEST(TypesNull, WhatMayBeFalseIsPartOfAnAnd) {
    const auto held = [](const std::string& left) {
        return at("ruby",
                  "class Store\n  def ok = true\n  def again = self\nend\nclass A\n"
                  "  def f(key)\n    store = Store.new\n    held = " +
                      left + " && Store.new\n  end\nend\n",
                  "held =");
    };
    EXPECT_EQ(held("key"), "<none>") << "`false`, for all this file knows";
    EXPECT_EQ(held("true"), "<none>") << "a boolean";
    EXPECT_EQ(held("store.ok"), "<none>");
    EXPECT_EQ(held("store"), "Store") << "never false, so never the result";
    EXPECT_EQ(held("store.again"), "Store");
    EXPECT_EQ(held("nil"), "Store") << "nil aside, as everywhere";
}

// ---- arrays ----------------------------------------------------------------

TEST(TypesArrays, AClassCalledArrayIsNoArray) {
    const std::string java = "class Store {}\nclass Array<T> { T one() { return null; } }\n"
                             "class A { Array<Store> a; Store[] b; void f() {\n"
                             "  var x = a; var y = b; var z = a.one(); var w = b[0]; } }\n";
    EXPECT_EQ(at("java", java, "x ="), "Array<Store>");
    EXPECT_EQ(at("java", java, "y ="), "Store[]");
    EXPECT_EQ(at("java", java, "z ="), "Store");
    EXPECT_EQ(at("java", java, "w ="), "Store");
    const std::string go = "package p\ntype Store struct{}\ntype Array[T any] struct{ v T }\n"
                           "func f(a Array[Store], b []Store) { x := a; y := b }\n";
    EXPECT_EQ(at("go", go, "x :="), "Array[Store]");
    EXPECT_EQ(at("go", go, "y :="), "[]Store");
    const std::string csharp =
        "class Store {}\nclass Array<T> {}\n"
        "class A { void F(Array<Store> a, Store[] b) { var x = a; var y = b; } }\n";
    EXPECT_EQ(at("csharp", csharp, "x ="), "Array<Store>");
    EXPECT_EQ(at("csharp", csharp, "y ="), "Store[]");
    const std::string ts = "class Array<T> { one!: T; }\nclass Store {}\n"
                           "const a = new Array<Store>();\nconst b = [new Store()];\n"
                           "const c = a[0];\n";
    EXPECT_EQ(at("typescript", ts, "a ="), "Array<Store>");
    EXPECT_EQ(at("typescript", ts, "b ="), "Store[]");
    EXPECT_EQ(at("typescript", ts, "c ="), "<none>");
}

TEST(TypesArrays, AnArrayIsNoClassOfAnotherFile) {
    EXPECT_EQ(receiver_of("java", "class A { void f(Store[] b) { b.clone(); } }", "clone"), "");
    EXPECT_EQ(receiver_of("csharp", "class A { void F(Store[] b) { b.Clone(); } }", "Clone"), "");
}

} // namespace
