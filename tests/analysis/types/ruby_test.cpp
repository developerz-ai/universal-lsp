// Ruby (plugins/ruby/plugin.lua `types`): no declared types, so a name, an
// instance variable or a method's result has a type when every value written
// to it agrees — and what must stay unknown: parameters, writable attributes,
// values that differ, a module's `self`, another class of the same name.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

std::string at(std::string_view text, std::string_view needle, std::size_t shift = 0) {
    const std::string source(text);
    return test::type_at(test::infer_text("ruby", source), source, needle, shift);
}

/// The type column extraction stores for the definition `name`.
std::string stored(std::string_view text, std::string_view name) {
    const auto f = test::extract("ruby", text);
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.str(f.defs.qualified_name[d]) == name) {
            return std::string(f.str(f.defs.type[d]));
        }
    }
    return "<no definition>";
}

const std::string kStore = "class Store\n  def get(key) = key\n  def again = self\nend\n";

// `_1`..`_9` and `it` are a block's own parameters, not methods of `self`: what one of
// them is, nothing here says, and a call on it has no receiver to look a method up in.
TEST(TypesRuby, ABlocksImplicitParameterIsNoCall) {
    for (const std::string name : {"_1", "_2", "it"}) {
        const auto f = test::extract("ruby", "class S\n  def area = 1\nend\n[S.new].each { " +
                                                 name + ".area }\n");
        bool seen = false;
        for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
            if (f.str(f.refs.name[r]) == "area") {
                seen = true;
                EXPECT_NE(f.refs.receiver_via[r], extract::TypeVia::call_result) << name;
                EXPECT_EQ(f.str(f.refs.receiver_type[r]), "") << name;
            }
        }
        EXPECT_TRUE(seen) << name;
    }
}

TEST(TypesRuby, AMethodReturnsItsLastExpression) {
    const auto result = [](const std::string& body) {
        return stored(kStore + "class A\n  def f(key)\n" + body + "  end\nend\n", "A::f");
    };
    EXPECT_EQ(result("    key\n    Store.new\n"), "::Store");
    EXPECT_EQ(result("    if key\n      Store.new\n    else\n      Store.new\n    end\n"),
              "::Store");
    EXPECT_EQ(result("    key ? Store.new : Store.new\n"), "::Store");
    EXPECT_EQ(result("    case key\n    when 1 then Store.new\n    else Store.new\n    end\n"),
              "::Store");
    EXPECT_EQ(result("    return Store.new if key\n\n    Store.new\n"), "::Store");
    // A branch that raises gives nothing to call. One that may give nil is no
    // proof: nil answers calls of its own (`nil.to_s`).
    EXPECT_EQ(result("    Store.new if key\n"), "");
    EXPECT_EQ(result("    return nil if key\n\n    Store.new\n"), "");
    EXPECT_EQ(result("    raise \"no\" unless key\n    Store.new\n"), "::Store");
    EXPECT_EQ(result("    if key\n      raise \"no\"\n    else\n      Store.new\n    end\n"),
              "::Store");
    EXPECT_EQ(result("    Store.new\n  rescue IOError\n    Store.new\n"), "::Store");
    EXPECT_EQ(result("    Store.new\n  ensure\n    key.close\n"), "::Store");
    // Another file may open the class again and write `@held` (extract::kHeld).
    EXPECT_EQ(result("    @held ||= Store.new\n"), "held:::A.@held;::Store");
}

TEST(TypesRuby, AMethodWhoseValuesDifferHasNoType) {
    const auto result = [](const std::string& body) {
        return stored(kStore + "class A\n  def f(key)\n" + body + "  end\nend\n", "A::f");
    };
    EXPECT_EQ(result("    return key if key\n\n    Store.new\n"), "");
    EXPECT_EQ(result("    return A.new if key\n\n    Store.new\n"), "");
    EXPECT_EQ(result("    return Store.new, key if key\n\n    Store.new\n"), "");
    EXPECT_EQ(result("    if key\n      key\n    else\n      Store.new\n    end\n"), "");
    EXPECT_EQ(result("    Store.new\n  rescue IOError\n    key\n"), "");
    EXPECT_EQ(result("    key || Store.new\n"), "");
    EXPECT_EQ(result("    key && Store.new\n"), ""); // `key` itself, when it is false
    EXPECT_EQ(result("    case key\n    in [a] then a\n    else Store.new\n    end\n"), "");
    EXPECT_EQ(result("    nil\n"), "");
    EXPECT_EQ(result(""), "");
}

TEST(TypesRuby, ANameHasTheTypeEveryWriteAgreesOn) {
    const auto held = [](const std::string& body) {
        return at(kStore + "class A\n  def f(key)\n" + body + "    held.get(1)\n  end\nend\n",
                  "held.get");
    };
    EXPECT_EQ(held("    held = Store.new\n"), "Store");
    EXPECT_EQ(held("    held = nil\n    held = Store.new if key\n"), "Store | nil")
        << "nil when key is false";
    EXPECT_EQ(held("    held = Store.new\n    key.each { held = Store.new }\n"), "Store");
    // Any one of these makes it unknown, wherever it is written.
    EXPECT_EQ(held("    held = Store.new\n    held = key\n"), "<none>");
    EXPECT_EQ(held("    held = Store.new\n    key.each { |k| held = k }\n"), "<none>");
    EXPECT_EQ(held("    held = Store.new\n    held, other = key\n"), "<none>");
    EXPECT_EQ(held("    held = Store.new\n    for held in key do end\n"), "<none>");
    EXPECT_EQ(held("    held = Store.new\n    begin\n    rescue => held\n    end\n"), "<none>");
    EXPECT_EQ(held("    held = Store.new\n    held += key\n"), "<none>");
    EXPECT_EQ(held("    held = Store.new\n    held ||= key\n"), "<none>");
    EXPECT_EQ(held("    held = Store.new\n    case key\n    in [held] then 1\n    end\n"),
              "<none>");
    EXPECT_EQ(held("    held = Store.new\n    key => {held:}\n"), "<none>");
}

TEST(TypesRuby, AParameterIsWhatTheCallerPassed) {
    EXPECT_EQ(at(kStore + "def f(held = Store.new)\n  held.get(1)\nend\n", "held.get"), "<none>");
    EXPECT_EQ(at(kStore + "def f(held: Store.new)\n  held.get(1)\nend\n", "held.get"), "<none>");
    EXPECT_EQ(at(kStore + "def f(held)\n  held = Store.new\n  held.get(1)\nend\n", "held.get"),
              "<none>");
    EXPECT_EQ(at(kStore + "held = Store.new\n[1].each { |held| held.get(1) }\n", "held.get"),
              "<none>");
    EXPECT_EQ(at(kStore + "held = Store.new\n[1].each { |x; held| held.get(1) }\n", "held.get"),
              "<none>");
}

TEST(TypesRuby, ABlockSeesTheNamesAroundItAMethodDoesNot) {
    EXPECT_EQ(at(kStore + "held = Store.new\n[1].each { held.get(1) }\n", "held.get"), "Store");
    EXPECT_EQ(at(kStore + "held = Store.new\ndef f\n  held.get(1)\nend\n", "held.get"), "<none>");
    EXPECT_EQ(at(kStore + "held = Store.new\nclass B\n  held.get(1)\nend\n", "held.get"), "<none>");
}

TEST(TypesRuby, AnInstanceVariableIsTheClasss) {
    const std::string text = kStore + "class A\n  def initialize(key)\n    @store = Store.new\n"
                                      "    @key = key\n    @mixed = Store.new\n  end\n"
                                      "  def mix = @mixed = 1\n"
                                      "  def f\n    @store.get(1)\n    @key.get(1)\n"
                                      "    @mixed.get(1)\n  end\nend\n"
                                      "class B\n  def g = @store.again\nend\n";
    EXPECT_EQ(at(text, "@store.get"), "Store");
    EXPECT_EQ(at(text, "@key.get"), "<none>");
    EXPECT_EQ(at(text, "@mixed.get"), "<none>");
    EXPECT_EQ(at(text, "@store.again"), "<none>");
    // The class's own `@store` is not its instances'.
    EXPECT_EQ(at(kStore + "class A\n  def self.up = @store = Store.new\n"
                          "  def f = @store.get(1)\nend\n",
                 "@store.get"),
              "<none>");
}

TEST(TypesRuby, ABlockThatMayRunOnAnotherSelfWritesWhoKnowsWhere) {
    const auto held = [](const std::string& more) {
        return at(kStore + "class A\n  def initialize(key)\n    @store = Store.new\n  end\n" +
                      more + "  def f = @store.get(1)\nend\n",
                  "@store.get");
    };
    EXPECT_EQ(held(""), "Store");
    EXPECT_EQ(held("  def g(x) = x.each { @store = Store.new }\n"), "Store");
    EXPECT_EQ(held("  define_method(:g) { |x| @store = x }\n"), "<none>");
    EXPECT_EQ(held("  setup { @store = 1 }\n"), "<none>");
    EXPECT_EQ(held("  def g(x) = instance_exec(x) { |v| @store = v }\n"), "<none>");
    EXPECT_EQ(at(kStore + "class A\n  def initialize = @store = Store.new\n"
                          "  def f(o) = o.instance_eval { @store.get(1) }\nend\n",
                 "@store.get"),
              "<none>");
}

TEST(TypesRuby, AReaderHasTheVariablesTypeAWritableOneNone) {
    const std::string text = kStore + "class A\n  attr_reader :held\n  attr_accessor :open\n"
                                      "  attr_writer :sent\n"
                                      "  def initialize\n    @held = Store.new\n"
                                      "    @open = Store.new\n    @sent = Store.new\n  end\nend\n";
    EXPECT_EQ(stored(text, "A::held"), "held:::A.@held;::Store");
    EXPECT_EQ(stored(text, "A::open"), "");
    EXPECT_EQ(stored(text, "A::@held"), "held:::A.@held;::Store");
    EXPECT_EQ(stored(text, "A::@open"), "");
    EXPECT_EQ(stored(text, "A::@sent"), "");
}

TEST(TypesRuby, SelfIsWhatTheMethodIsCalledOn) {
    const std::string text = "class A\n  def self.build(x) = new(x)\n  def again = self\n"
                             "  def copy = self.class.new\n  def fresh = A.new\nend\n";
    EXPECT_EQ(stored(text, "A::build"), "self");
    EXPECT_EQ(stored(text, "A::again"), "self");
    EXPECT_EQ(stored(text, "A::copy"), "");
    EXPECT_EQ(stored(text, "A::fresh"), "::A");
    EXPECT_EQ(at(text + "made = A.build(1).again\nmade.fresh\n", "made.fresh"), "A");
    // The class method is no method of an instance, nor the other way round.
    EXPECT_EQ(at(text + "made = A.new.build(1)\nmade.fresh\n", "made.fresh"), "<none>");
    EXPECT_EQ(at(text + "made = A.again\nmade.fresh\n", "made.fresh"), "<none>");
}

TEST(TypesRuby, AConstantIsMadeOnceByTheClassThatWritesIt) {
    // `Child::FIRST` is the same Store: `self` was the class whose body ran.
    EXPECT_EQ(stored("class Store\n  FIRST = new\nend\n", "Store::FIRST"), "::Store");
    EXPECT_EQ(stored("class Store\n  def self.open = new\nend\n", "Store::open"), "self");
}

TEST(TypesRuby, AClassWithItsOwnNewReturnsWhatThatDoes) {
    const std::string text = kStore + "class A\n  def self.new(key) = key\nend\n"
                                      "class B\n  class << self\n    def new = Store.new\n"
                                      "  end\nend\n";
    EXPECT_EQ(at(text + "made = A.new(1)\nmade.get(1)\n", "made.get"), "<none>");
    EXPECT_EQ(at(text + "made = B.new\nmade.get(1)\n", "made.get"), "Store");
}

// `new` is looked for no deeper than the search for any member: a class whose
// chain runs past it may inherit a `self.new` that makes something else.
TEST(TypesRuby, ANewPastTheSearchDepthIsUnknown) {
    const auto made = [](int subclasses) {
        std::string text = kStore + "class Base\n  def self.new = Store.new\nend\n";
        std::string above = "Base";
        for (int i = 1; i <= subclasses; ++i) {
            const auto name = "C" + std::to_string(i);
            text += "class " + name + " < " + above + "\nend\n";
            above = name;
        }
        return at(text + "made = " + above + ".new\nmade.get(1)\n", "made.get");
    };
    EXPECT_EQ(made(8), "Store") << "Base is within the search";
    EXPECT_EQ(made(9), "<none>") << "Base is past it: its `new` may decide";
}

// `class Child < Alias`: which class `Alias` names is a value, not known while
// the class is read; Child inherits whatever `new` that class has.
TEST(TypesRuby, ASuperclassNamedThroughAConstantMakesAnUnknownInstance) {
    const std::string text = kStore + "class Base\n  def self.new = Store.new\nend\n"
                                      "Alias = Base\nclass Child < Alias\nend\n"
                                      "made = Child.new\nmade.get(1)\n";
    EXPECT_EQ(at(text, "made.get"), "<none>");
}

// `class Child < Base` reads `Base` where the class statement is, before its
// body opens: a `Child::Base` nested inside is not the superclass.
TEST(TypesRuby, ASuperclassIsNamedFromOutsideTheClass) {
    const std::string text = kStore + "class Base\nend\n"
                                      "class Child < Base\n  class Base\n"
                                      "    def self.new = Store.new\n  end\nend\n"
                                      "made = Child.new\nmade.get(1)\n";
    EXPECT_EQ(at(text, "made.get"), "Child");
}

// A class statement, a class body and a script run as they are read: a
// constant they name is whichever is declared by then, never one declared
// later. A method's body runs once called, when the file has loaded.
TEST(TypesRuby, ALaterDeclarationDoesNotChangeWhatAnEarlierStatementNamed) {
    const std::string later = "  class Base\n    def self.new = Store.new\n  end\n";
    const std::string text = kStore + "class Base\nend\nmodule M\n  class Child < Base\n  end\n" +
                             later + "end\nmade = M::Child.new\nmade.get(1)\n";
    EXPECT_EQ(at(text, "made.get"), "M::Child") << "the superclass is ::Base";
    const std::string first =
        kStore + "class Base\nend\nmodule M\n  FIRST = Base.new\n" + later + "end\n";
    EXPECT_EQ(stored(first, "M::FIRST"), "::Base");
}

// A method's body runs whenever it is called, maybe while the file still
// loads (`EARLY = A.new.f`): a constant it names is certain only when one
// declaration answers at every point of the file.
TEST(TypesRuby, AMethodNamesAConstantOnlyWhereNoLaterOneHidesAnother) {
    const std::string later = "  class Base\n    def self.new = Store.new\n  end\n";
    const std::string method = "  class A\n    def f = Base.new\n  end\n  EARLY = A.new.f\n";
    EXPECT_EQ(stored(kStore + "class Base\nend\nmodule M\n" + method + later + "end\n", "M::A::f"),
              "")
        << "::Base before M::Base is declared, M::Base after";
    EXPECT_EQ(stored(kStore + "module M\n" + method + later + "end\n", "M::A::f"), "::Store")
        << "M::Base alone answers";
    EXPECT_EQ(stored(kStore + "module M\n" + later + method + "end\nclass Base\nend\n", "M::A::f"),
              "::Store")
        << "M::Base hides ::Base from before ::Base exists";
}

// Ruby looks a constant up lexically, then in the class's ancestors, then at
// the top level: before `Child::Item` is declared, a method of a class with
// an ancestor may get the ancestor's `Item`, which this file may not show.
TEST(TypesRuby, AMethodOfAClassWithAncestorsNamesNoConstantDeclaredAfterIt) {
    const std::string body = "  def f = Item.new\n  EARLY = new.f\n  class Item\n  end\nend\n";
    const std::string base = "class Base\n  class Item\n  end\nend\n";
    EXPECT_EQ(stored(base + "class Child < Base\n" + body, "Child::f"), "")
        << "Base::Item before Child::Item is declared";
    EXPECT_EQ(
        stored("module Mixin\n  class Item\n  end\nend\nclass Child\n  include Mixin\n" + body,
               "Child::f"),
        "")
        << "Mixin::Item before Child::Item is declared";
    EXPECT_EQ(stored(base + "class Child\n" + body, "Child::f"), "::Child::Item")
        << "no ancestor: a forward reference";
    // An `include` the body runs under a condition is an ancestor too.
    const std::string mixin = "module Mixin\n  class Item\n  end\nend\n";
    for (const std::string include :
         {"  include Mixin if true\n", "  if ENV['X']\n    include Mixin\n  end\n",
          "  unless ENV['X']\n    include Mixin\n  end\n", "  begin\n    include Mixin\n  end\n"}) {
        EXPECT_EQ(stored(mixin + "class Child\n" + include + body, "Child::f"), "") << include;
    }
}

// Ruby looks a constant up in the class's ancestors before the top level: in
// a class with an ancestor, a name its own nesting does not answer may be the
// ancestor's, which this file need not show. Left by name to the resolver,
// which sees the ancestors (resolve_ruby_constants_test.cpp). A nested
// class's `include` is that class's alone.
TEST(TypesRuby, AnAncestorsConstantComesBeforeTheTopLevels) {
    const std::string items = "class Item\nend\nmodule M\n  class Item\n  end\nend\n";
    EXPECT_EQ(stored(items + "class C\n  include M\n  def f = Item.new\nend\n", "C::f"),
              "Item . new()~.")
        << "M::Item, not ::Item: the resolver's to find";
    EXPECT_EQ(stored(items + "class C < Object\n  def f = Item.new\nend\n", "C::f"),
              "Item . new()~.")
        << "a superclass of another file may hold an Item";
    EXPECT_EQ(stored(items + "class C\n  def f = Item.new\nend\n", "C::f"), "::Item")
        << "no ancestor: the top level's";
    EXPECT_EQ(stored(items + "class C\n  class Inner\n    include M\n  end\n"
                             "  def f = Item.new\nend\n",
                     "C::f"),
              "::Item")
        << "Inner's ancestor is not C's";
    EXPECT_EQ(stored(items + "class C\n  include M\n  def f = ::Item.new\nend\n", "C::f"), "::Item")
        << "spelled from the top level";
}

// `class Base < Base` in a module reads its superclass before the class it
// opens exists: the outer Base, never itself.
TEST(TypesRuby, AClassIsNotItsOwnSuperclass) {
    const std::string text = kStore + "class Base\n  def self.new = Store.new\nend\n"
                                      "module M\n  class Base < Base\n  end\nend\n"
                                      "made = M::Base.new\nmade.get(1)\n";
    EXPECT_EQ(at(text, "made.get"), "Store") << "M::Base inherits ::Base's `new`";
}

TEST(TypesRuby, AModulesSelfIsWhoeverIncludesIt) {
    const std::string text = kStore + "module M\n  def held = Store.new\n"
                                      "  def f\n    it = held\n    it.get(1)\n  end\n"
                                      "  def me = self\nend\n";
    EXPECT_EQ(at(text, "it.get"), "<none>");
    EXPECT_EQ(stored(text, "M::held"), "::Store");
}

TEST(TypesRuby, ANameInAModuleIsThatModulesClass) {
    const std::string text = "class Store\n  def a = 1\nend\nmodule Shop\n"
                             "  class Store\n    def b = 1\n  end\n"
                             "  class A\n    def f = Store.new\n    def g = ::Store.new\n"
                             "    def h = Elsewhere::Store.new\n  end\nend\n";
    EXPECT_EQ(stored(text, "Shop::A::f"), "::Shop::Store");
    EXPECT_EQ(at(text, "Store.new\n    def g"), "singleton(Shop::Store)");
    EXPECT_EQ(stored(text, "Shop::A::g"), "::Store");
    EXPECT_EQ(stored(text, "Shop::A::h"), "Elsewhere::Store . new()~.")
        << "another file's class: its `new` may be its own";
}

TEST(TypesRuby, ARedefinedMethodHasNoType) {
    const auto called = [](const std::string& methods) {
        return at(kStore + "class A\n" + methods + "end\nheld = A.new.f\nheld.get(1)\n",
                  "held.get");
    };
    EXPECT_EQ(called("  def f = Store.new\n"), "Store");
    EXPECT_EQ(called("  def f = Store.new\n  def f = 1\n"), "<none>");
    EXPECT_EQ(called("  def f = Store.new\n  def f(x) = x\n"), "<none>");
    EXPECT_EQ(called("  def f = Store.new\n  if ENV['X']\n    def f = 1\n  end\n"), "<none>");
    EXPECT_EQ(called("  def f = Store.new\n  alias f g\n"), "<none>");
    EXPECT_EQ(called("  def f = Store.new\n  alias_method :f, :g\n"), "<none>");
    EXPECT_EQ(called("  def f = Store.new\n  define_method(:f) { 1 }\n"), "<none>");
}

TEST(TypesRuby, AHalfTypedMethodIsNoCrash) {
    // Typing `def ` above `@repo = x` makes the variable the method's name.
    EXPECT_EQ(at("def @repo\nend\nrepo = 1\n", "repo = 1"), "Integer");
    EXPECT_EQ(at("class A\n  def f\n    def @repo\n    end\n    n = 1\n  end\nend\n", "n = 1"),
              "Integer");
}

TEST(TypesRuby, HoverIsSpelledLikeRbs) {
    const std::string text = kStore + "class A\n  def f(key) = Store.new\nend\n"
                                      "a = 1\nb = \"s\"\nc = true\nd = Store\n";
    EXPECT_EQ(at(text, "a = 1"), "Integer");
    EXPECT_EQ(at(text, "b = "), "String");
    EXPECT_EQ(at(text, "c = "), "bool");
    EXPECT_EQ(at(text, "d = "), "singleton(Store)");
    EXPECT_EQ(at(text, "f(key)"), "(?) -> Store");
}

} // namespace
