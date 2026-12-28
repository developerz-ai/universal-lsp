// Kotlin (plugins/kotlin/plugin.lua `types`): declared types, a property's or
// local's from its value, members with and without `this`, branches as values,
// extension functions — and what must stay unknown: a lambda that runs on
// another object, smart casts, delegates, overloads.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

const std::string kStore = "class Store {\n"
                           "  fun get(key: String): String = key\n"
                           "  fun next(): Store { return this }\n"
                           "  companion object { fun open(): Store = Store() }\n"
                           "}\n"
                           "class Cache { fun get(key: String): String = key }\n";

/// The type of `needle` in a method of a class with a few members.
std::string in_method(const std::string& body, std::string_view needle, std::size_t shift = 0) {
    const std::string source = kStore +
                               "class Repo(val store: Store, plain: Cache) {\n"
                               "  val cache = Cache()\n"
                               "  var main: Store = Store()\n"
                               "  val later by lazy { Store() }\n"
                               "  fun find(id: String): Store? = store\n"
                               "  fun spare() = Cache()\n"
                               "  fun pick(id: Int): Store = store\n"
                               "  fun pick(id: String): Cache = cache\n"
                               "  fun f(given: Store, any: Any, all: List<Store>) {\n" +
                               body + "\n  }\n}\n";
    return test::type_at(test::infer_text("kotlin", source), source, needle, shift);
}

/// The type column extraction stores for the definition `name`.
std::string stored(std::string_view text, std::string_view name) {
    const auto f = test::extract("kotlin", text);
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.str(f.defs.qualified_name[d]) == name) {
            return std::string(f.str(f.defs.type[d]));
        }
    }
    return "<no definition>";
}

TEST(TypesKotlin, ALocalHasItsDeclaredOrItsValuesType) {
    EXPECT_EQ(in_method("val x = given", "x ="), "Store");
    EXPECT_EQ(in_method("val x: Store? = null\nval y = x", "y ="), "Store?");
    EXPECT_EQ(in_method("val x = Store()", "x ="), "Store");
    EXPECT_EQ(in_method("val x = given.next().next()", "x ="), "Store");
    EXPECT_EQ(in_method("val x = this.find(\"a\")!!.next()", "x ="), "Store");
    EXPECT_EQ(in_method("val x = this.find(\"a\")?.next()", "x ="), "Store?");
    EXPECT_EQ(in_method("val x = any as Cache", "x ="), "Cache");
    EXPECT_EQ(in_method("val x = any as? Cache", "x ="), "Cache?");
}

TEST(TypesKotlin, AMemberIsReadWithAndWithoutThis) {
    EXPECT_EQ(in_method("val x = store", "x ="), "Store") << "a constructor's `val`";
    EXPECT_EQ(in_method("val x = this.store", "x ="), "Store");
    EXPECT_EQ(in_method("val x = cache", "x ="), "Cache");
    EXPECT_EQ(in_method("val x = main", "x ="), "Store");
    EXPECT_EQ(in_method("val x = this.spare()", "x ="), "Cache");
    EXPECT_EQ(in_method("val x = plain", "x ="), "<none>")
        << "a parameter of the constructor only, which no method sees";
}

TEST(TypesKotlin, ABranchIsAValueWhenAllOfItAgrees) {
    EXPECT_EQ(in_method("val x = if (any == 1) store else given", "x ="), "Store");
    EXPECT_EQ(in_method("val x = if (any == 1) store else cache", "x ="), "<none>");
    EXPECT_EQ(in_method("val x = when (any) { 1 -> store\n else -> given }", "x ="), "Store");
    EXPECT_EQ(in_method("val x = when (any) { 1 -> store\n else -> cache }", "x ="), "<none>");
    EXPECT_EQ(in_method("val x = this.find(\"a\") ?: given", "x ="), "Store");
    EXPECT_EQ(in_method("val x = this.find(\"a\") ?: return", "x ="), "Store");
    EXPECT_EQ(in_method("val x = this.find(\"a\") ?: throw Oops()", "x ="), "Store");
    EXPECT_EQ(in_method("val x = any ?: cache", "x ="), "Any") << "never null: never `cache`";
}

TEST(TypesKotlin, ANameEndsWithItsBlock) {
    EXPECT_EQ(in_method("if (any == 1) { val store = Cache() }\nval x = store", "x ="), "Store");
    EXPECT_EQ(in_method("for (store in listOf(1)) { }\nval x = store", "x ="), "Store");
    EXPECT_EQ(in_method("for (store in listOf(1)) { val x = store }", "x ="), "<none>");
    EXPECT_EQ(in_method("listOf(1).map { store -> val x = store }", "x ="), "<none>");
    EXPECT_EQ(in_method("try { } catch (store: Cache) { }\nval x = store", "x ="), "Store");
    EXPECT_EQ(in_method("val (store, other) = any\nval x = store", "x ="), "<none>");
}

TEST(TypesKotlin, ALambdaMayRunOnAnotherObject) {
    EXPECT_EQ(in_method("any.apply { val x = store }", "x ="), "<none>")
        << "the other object may have a `store` of its own";
    EXPECT_EQ(in_method("with(any) { val x = this.store }", "x ="), "<none>");
    EXPECT_EQ(in_method("any.apply { val x = given }", "x ="), "Store") << "no member";
    EXPECT_EQ(in_method("all.forEach { val x = store }", "x ="), "Store");
    // Or an extension `apply` of another file's: the resolver looks (FileTypes::foreign_path).
    EXPECT_EQ(in_method("val x = Cache().apply { get(\"k\") }", "x ="), "<none>");
    EXPECT_EQ(in_method("val x = Cache().also { it.get(\"k\") }", "x ="), "<none>");
    EXPECT_EQ(in_method("val x = Cache().let { it.get(\"k\") }", "x ="), "<none>");
    EXPECT_EQ(in_method("val o = object : Run { fun g() { val x = store } }", "x ="), "<none>");
}

// `launch { ... }` runs on a CoroutineScope: a library's, with no `store` of a class here.
TEST(TypesKotlin, ALibrarysBlockStillSeesTheClass) {
    for (const std::string call : {"launch", "scope.launch", "runTest", "withContext(io)"}) {
        EXPECT_EQ(in_method(call + " { val x = store }", "x ="), "Store") << call;
        EXPECT_EQ(in_method(call + " { val x = this.store }", "x ="), "<none>") << call;
        EXPECT_EQ(in_method(call + " { any.apply { val x = store } }", "x ="), "<none>") << call;
    }
}

TEST(TypesKotlin, WhatNothingProvesIsUnknown) {
    EXPECT_EQ(in_method("val x = pick(1)", "x ="), "<none>") << "overloads";
    EXPECT_EQ(in_method("val x = later", "x ="), "<none>") << "a delegate's value";
    EXPECT_EQ(in_method("val x = all.first()", "x ="), "<none>");
    EXPECT_EQ(in_method("val x = all[0]", "x ="), "<none>");
    EXPECT_EQ(in_method("val x = this@Other.store", "x ="), "<none>");
}

TEST(TypesKotlin, AnExtensionsThisIsItsReceiver) {
    const std::string text = kStore + "fun Store.twice(): Store = this.next()\n"
                                      "fun Store.other(): Store { val x = this\n return x }\n"
                                      "class App(val store: Cache) {\n"
                                      "  fun Store.inner() { val y = this }\n"
                                      "  fun run() { val z = inner() }\n}\n";
    const auto in = test::infer_text("kotlin", text);
    EXPECT_EQ(test::type_at(in, text, "x ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "y ="), "Store");
    EXPECT_EQ(stored(text, "App.store"), "Cache");
    EXPECT_EQ(stored("fun <T> T.same(): T = this\n", "same"), "") << "a type parameter";
}

TEST(TypesKotlin, WhatIsStoredForOtherFiles) {
    const std::string text = kStore + "class Box<T>(val value: T) { fun give(): T = value }\n"
                                      "class A(val held: Store, plain: Cache) {\n"
                                      "  val made = Cache()\n"
                                      "  val typed: Store get() = Store()\n"
                                      "  val derived get() = Store()\n"
                                      "  fun short() = Cache()\n"
                                      "  fun unit() { Store() }\n"
                                      "  fun block(): Store { return held }\n}\n";
    EXPECT_EQ(stored(text, "A.held"), "Store");
    EXPECT_EQ(stored(text, "A.made"), "Cache");
    EXPECT_EQ(stored(text, "A.typed"), "Store");
    EXPECT_EQ(stored(text, "A.derived"), "");
    EXPECT_EQ(stored(text, "A.short"), "Cache");
    EXPECT_EQ(stored(text, "A.unit"), "") << "a block's last line is not its result";
    EXPECT_EQ(stored(text, "A.block"), "Store");
    EXPECT_EQ(stored(text, "Box.value"), "") << "a type parameter is no class";
    EXPECT_EQ(stored(text, "Box.give"), "");
    EXPECT_EQ(stored("inline fun <reified R> make(of: Any): R = of as R\n", "make"), "");
}

// A qualified name is kept whole, with type arguments or without: its first
// segment is a package, and its last alone would be the class of this file.
TEST(TypesKotlin, AQualifiedAnnotationIsItsWholePath) {
    const std::string text = kStore + "class Box<T>(val value: T)\n"
                                      "class W(val near: Box<Store>, val far: shop.Box<Store>,\n"
                                      "        val plain: shop.Store)\n";
    EXPECT_EQ(stored(text, "W.near"), "Box");
    EXPECT_EQ(stored(text, "W.far"), "shop.Box<Store>");
    EXPECT_EQ(stored(text, "W.plain"), "shop.Store");
}

// A qualified base is another package's class: a local of its last name is
// not it, and what it has is unknown.
TEST(TypesKotlin, AQualifiedBaseIsNoLocalClass) {
    const std::string text = kStore + "open class Repo { fun local(): Store = Store() }\n"
                                      "class Child : shop.Repo()\n"
                                      "class Near : Repo()\n"
                                      "fun f() {\n  val got = Child().local()\n"
                                      "  val near = Near().local()\n}\n";
    const auto inferred = test::infer_text("kotlin", text);
    EXPECT_EQ(test::type_at(inferred, text, "got"), "<none>");
    EXPECT_EQ(test::type_at(inferred, text, "near"), "Store");
}

TEST(TypesKotlin, HoverIsSpelledAsTheLanguageIs) {
    const std::string text = kStore + "fun all(n: Int): List<Store> = listOf()\n";
    const auto in = test::infer_text("kotlin", text);
    EXPECT_EQ(test::type_at(in, text, "get(key"), "(String) -> String");
    EXPECT_EQ(test::type_at(in, text, "all(n"), "(Int) -> List<Store>");
    EXPECT_EQ(in_method("val x = if (any == 1) ({ all }) else null", "x ="), "(() -> List<Store>)?")
        << "a callback, or null";
    EXPECT_EQ(in_method("val x = { if (any == 1) all else null }", "x ="), "() -> List<Store>?");
}

TEST(TypesKotlin, AnIntegerLiteralIsAnIntWhereAnIntHoldsIt) {
    EXPECT_EQ(in_method("val x = 2147483647", "x ="), "Int");
    EXPECT_EQ(in_method("val x = 2147483648", "x ="), "Long");
    EXPECT_EQ(in_method("val x = 0xFFFFFFFF", "x ="), "Long");
    EXPECT_EQ(in_method("val x = 1L", "x ="), "Long");
}

TEST(TypesKotlin, OnlyTheNotNullAssertionDropsTheNull) {
    EXPECT_EQ(in_method("var n: Int? = null\nval old = n++", "old ="), "Int?");
    EXPECT_EQ(in_method("val s: Store? = null\nval t = s!!", "t ="), "Store");
}

} // namespace
