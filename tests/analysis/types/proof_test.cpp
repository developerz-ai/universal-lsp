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

// ---- a scope function is told by more than its name ------------------------

TEST(TypesNames, AMemberNamedLikeAScopeFunctionGivesItsOwnResult) {
    const std::string kotlin = "class B { fun hit() {} }\n"
                               "class A { fun apply(block: () -> Unit): B = B()\n fun hit() {} }\n"
                               "class C { fun hit() {} }\n"
                               "class D : A() { }\n"
                               "fun f() { val x = A().apply { }\n val y = C().apply { }\n"
                               " val z = D().apply { } }\n";
    // Kotlin picks by the arguments, which are not compared: A's own `apply`
    // only if it takes the lambda, C's the standard one only if no file has
    // an extension `apply` (the resolver looks: resolve_member_or_else_test).
    EXPECT_EQ(at("kotlin", kotlin, "x ="), "<none>");
    EXPECT_EQ(at("kotlin", kotlin, "y ="), "<none>");
    EXPECT_EQ(at("kotlin", kotlin, "z ="), "<none>") << "inherited";
    const std::string ruby = "class B\nend\nclass A\n  def tap = B.new\n  def freeze = B.new\nend\n"
                             "class C\nend\n"
                             "x = A.new.tap { 1 }\ny = A.new.freeze\nz = C.new.tap { 1 }\n";
    EXPECT_EQ(at("ruby", ruby, "x ="), "B");
    EXPECT_EQ(at("ruby", ruby, "y ="), "B");
    EXPECT_EQ(at("ruby", ruby, "z ="), "C");
}

TEST(TypesNames, AScopeFunctionOnATypeOfAnotherFileIsTheResolversToTell) {
    EXPECT_EQ(receiver_of("kotlin", "fun f(a: Far) { a.apply { }.hit() }\n", "hit"),
              "Far apply()~");
    EXPECT_EQ(receiver_of("ruby", "Far.new.freeze.hit\n", "hit"), "Far . new()~. freeze()~");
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
    EXPECT_EQ(at("ruby", "class Far < Shop::Base\nend\nx = Far.new\n", "x ="), "<none>")
        << "its base is another file's: its `self.new` may return anything";
    EXPECT_EQ(at("ruby", classes + "x = Odd.new(2)\n", "x ="), "<none>");
}

// Whether another file's class, or a base of another file, has a constructor
// of its own is the resolver's to tell: the path asks for it, and for the
// class where it has none.
TEST(TypesConstructors, AConstructionAnotherFileDecidesIsTheResolversToTell) {
    EXPECT_EQ(at("ruby", "x = Repo.new\n", "x ="), "<none>");
    EXPECT_EQ(receiver_of("ruby", "x = Repo.new\nx.hit\n", "hit"), "Repo . new()~.");
    EXPECT_EQ(receiver_of("ruby", "class Far < Shop::Base\nend\nx = Far.new\nx.hit\n", "hit"),
              "::Far . new()~.");
    EXPECT_EQ(receiver_of("ruby", "class Near\nend\nx = Near.new\nx.hit\n", "hit"), "::Near")
        << "every class above it is this file's";
    EXPECT_EQ(receiver_of("python", "from m import Repo\nx = Repo()\nx.hit()\n", "hit"),
              "held:.x;Repo")
        << "a call of another file's name: the resolver looks for its `__new__`, and for who "
           "else writes the module's `x`";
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

TEST(TypesNames, ADecoratedFunctionGivesWhatItsDecoratorMadeOfIt) {
    const std::string text = "class Store: pass\nclass Cache: pass\n"
                             "def swap(f):\n    return lambda: Cache()\n"
                             "@swap\ndef make() -> Store:\n    return Store()\n"
                             "def plain() -> Store:\n    return Store()\n"
                             "x = make()\ny = plain()\n";
    EXPECT_EQ(at("python", text, "x ="), "<none>");
    EXPECT_EQ(at("python", text, "y ="), "Store");
    const auto f = test::extract("python", text);
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.str(f.defs.name[d]) == "make") {
            EXPECT_EQ(f.str(f.defs.type[d]), "") << "other files call it too";
        }
    }
}

TEST(TypesConstructors, AMetaclassMayMakeAnything) {
    const std::string text = "class Cache: pass\n"
                             "class Meta(type):\n    def __call__(cls):\n        return Cache()\n"
                             "class A(metaclass=Meta): pass\nclass B(A): pass\nclass C: pass\n"
                             "x = A()\ny = B()\nz = C()\n";
    EXPECT_EQ(at("python", text, "x ="), "<none>");
    EXPECT_EQ(at("python", text, "y ="), "<none>");
    EXPECT_EQ(at("python", text, "z ="), "C");
    // `Meta.__call__` runs before `__new__`: it decides, whatever `__new__` says.
    const std::string both = "class Cache: pass\nclass Store: pass\n"
                             "class Meta(type):\n    def __call__(cls):\n        return Cache()\n"
                             "class Plain(type): pass\n"
                             "class A(metaclass=Meta):\n"
                             "    def __new__(cls) -> Store:\n        return Store()\n"
                             "class B(metaclass=Plain): pass\n"
                             "class C(metaclass=abc.ABCMeta): pass\n"
                             "class D(metaclass=type): pass\n"
                             "x = A()\ny = B()\nz = C()\nw = D()\n";
    EXPECT_EQ(at("python", both, "x ="), "<none>");
    EXPECT_EQ(at("python", both, "y ="), "B") << "a metaclass of this file with no __call__";
    EXPECT_EQ(at("python", both, "z ="), "<none>") << "another file's may have one";
    EXPECT_EQ(at("python", both, "w ="), "D");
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

// ---- parameters of a class header ------------------------------------------

const std::string kTwo = "class Store { public int Put() => 1; }\n"
                         "class Cache { public int Put() => 1; }\n";

TEST(TypesHeaders, APrimaryConstructorsParameterIsNoMember) {
    const std::string base = "class Base { public Cache store; }\n";
    const auto in = [&](const std::string& header, const std::string& body) {
        return at("csharp", kTwo + base + header + " { void F() { " + body + " } }\n", "x =");
    };
    EXPECT_EQ(in("class Repo(Store store) : Base", "var x = this.store;"), "Cache");
    EXPECT_EQ(in("class Repo(Store store) : Base", "var x = store;"), "Cache")
        << "a member is found before a parameter";
    EXPECT_EQ(in("class Repo(Store store)", "var x = store;"), "Store");
    EXPECT_EQ(in("class Repo(Store store)", "var x = this.store;"), "<none>");
    EXPECT_EQ(in("struct Repo(Store store)", "var x = store;"), "Store");
    EXPECT_EQ(in("record Repo(Store store)", "var x = this.store;"), "Store");
    EXPECT_EQ(in("record struct Repo(Store store)", "var x = this.store;"), "Store");
    EXPECT_EQ(in("class Repo(Store store) : IFar", "var x = store;"), "<none>")
        << "the resolver sees what the base has";
}

TEST(TypesHeaders, AnInitializerReadsTheParameter) {
    const std::string text = kTwo + "class Base { public Cache store; }\n"
                                    "class Repo(Store store) : Base {\n"
                                    "  object a = store.Put();\n  public Cache b => store;\n"
                                    "  object c { get; } = store.Put();\n}\n";
    const auto f = test::extract("csharp", text);
    std::string seen;
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        if (f.str(f.refs.name[r]) == "Put") {
            seen += std::string(f.str(f.refs.receiver_type[r])) + " ";
        }
    }
    // Written in the file and in Repo, whose base may have a Store of its own.
    EXPECT_EQ(seen, "in:0/7:Store in:0/7:Store ");
    EXPECT_EQ(receiver_of("csharp",
                          "class Repo(IStore store) : IRepo { void F() { store.Put(); } }", "Put"),
              "in:0:Repo store~in:1:IStore")
        << "Repo is the file's, whatever IRepo has";
    const std::string kotlin = "class Store\nclass Cache\nval plain = Cache()\n"
                               "class A(plain: Store) { val x = plain\n"
                               "  init { val y = plain }\n  fun f() { val z = plain } }\n";
    EXPECT_EQ(at("kotlin", kotlin, "x ="), "Store");
    EXPECT_EQ(at("kotlin", kotlin, "y ="), "Store");
    EXPECT_EQ(at("kotlin", kotlin, "z ="), "Cache") << "a method never sees it";
}

TEST(TypesHeaders, AnInheritedNameHidesTheOuterClasss) {
    const auto java = [](const std::string& inner) {
        return at("java",
                  "class Store {}\nclass Cache {}\nclass Base { Cache s; }\n"
                  "class Outer { Store s; " +
                      inner + " { void f(Store local) { var x = s; var y = local; } } }\n",
                  "x =");
    };
    EXPECT_EQ(java("class In"), "Store");
    EXPECT_EQ(java("class In extends Far"), "<none>") << "Far may have one";
    EXPECT_EQ(java("class In extends Base"), "Cache");
    EXPECT_EQ(java("static class Plain { int n; } class In extends Plain"), "Store")
        << "this file shows that it has none";
    EXPECT_EQ(at("csharp",
                 kTwo + "class Outer { static Store s; class In : Far { void F() "
                        "{ var x = s; } } }\n",
                 "x ="),
              "<none>");
    EXPECT_EQ(at("kotlin",
                 "class Store\nclass Outer { val s = Store()\n inner class In : Far() {\n"
                 "  fun f() { val x = s } } }\n",
                 "x ="),
              "<none>");
}

// ---- extensions ------------------------------------------------------------

TEST(TypesExtensions, OneDeclaredInAClassIsSeenInItOnly) {
    const std::string text = "class Repo { fun size(): Repo = this }\nclass Store\nclass Cache\n"
                             "class Tools {\n  fun Repo.find(): Store = Store()\n"
                             "  fun f(r: Repo) { val va = r.find() }\n"
                             "  inner class In { fun h(r: Repo) { val vb = r.find() } }\n}\n"
                             "class More : Tools() { fun h(r: Repo) { val vc = r.find() } }\n"
                             "class Other { fun g(r: Repo) { val vd = r.find() } }\n"
                             "fun Repo.top(): Cache = Cache()\n"
                             "class Sub : Repo()\n"
                             "fun k(r: Repo, s: Sub) { val ve = r.top()\n val vi = s.top() }\n";
    EXPECT_EQ(at("kotlin", text, "va ="), "Store");
    EXPECT_EQ(at("kotlin", text, "vb ="), "Store");
    EXPECT_EQ(at("kotlin", text, "vc ="), "Store") << "inherited";
    EXPECT_EQ(at("kotlin", text, "vd ="), "<none>");
    EXPECT_EQ(at("kotlin", text, "ve ="), "Cache");
    EXPECT_EQ(at("kotlin", text, "vi ="), "Cache") << "an extension of its base";
}

TEST(TypesExtensions, TheNearestOneIsMeantAndAMemberBeforeAny) {
    const std::string text = "class Repo { fun own(): Repo = this }\nclass Store\nclass Cache\n"
                             "fun Repo.find(): Cache = Cache()\n"
                             "fun Repo.own(x: Int): Cache = Cache()\n"
                             "class Tools {\n  fun Repo.find(): Store = Store()\n"
                             "  fun f(r: Repo) { val va = r.find() }\n}\n"
                             "fun g(r: Repo) { val vb = r.find()\n val vc = r.own(1) }\n"
                             "fun h() { fun Repo.here(): Store = Store() }\n"
                             "fun i(r: Repo) { val vd = r.here() }\n";
    EXPECT_EQ(at("kotlin", text, "va ="), "Store");
    EXPECT_EQ(at("kotlin", text, "vb ="), "Cache");
    EXPECT_EQ(at("kotlin", text, "vc ="), "<none>") << "the arguments decide, which are not read";
    EXPECT_EQ(at("kotlin", text, "vd ="), "<none>") << "a local one";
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
    EXPECT_EQ(held("nil"), "nil") << "`Store.new` never runs";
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
