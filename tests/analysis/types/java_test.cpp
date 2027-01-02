// Java (plugins/java/plugin.lua `types`): declared types of locals, fields,
// parameters and results, `var`, `new`, members with and without `this`,
// static members — and what must stay unknown: overloads, members a class
// of this file does not declare, bounded wildcards.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

const std::string kRepo = "class Store {\n"
                          "  String get(String key) { return key; }\n"
                          "  Store next() { return this; }\n"
                          "}\n"
                          "class Repo {\n"
                          "  static int count = 0;\n"
                          "  Repo(Store s) { this.store = s; }\n"
                          "  static Repo create() { return new Repo(new Store()); }\n"
                          "  Store find(String id) {\n"
                          "    Store held = store;\n"
                          "    return this.store;\n"
                          "  }\n"
                          "  private final Store store;\n"
                          "}\n"
                          "class App {\n"
                          "  void main(Store[] all) {\n"
                          "    Repo repo = Repo.create();\n"
                          "    var found = repo.find(\"a\");\n"
                          "    var value = found.get(\"k\");\n"
                          "    var made = new Store();\n"
                          "    var chained = repo.find(\"b\").next().get(\"x\");\n"
                          "    var first = all[0];\n"
                          "    for (Store each : all) { var seen = each.next(); }\n"
                          "    Object cast = (Store) made;\n"
                          "    var casted = (Store) cast;\n"
                          "  }\n"
                          "}\n";

TEST(TypesJava, DeclaredTypesVarNewAndMembers) {
    const auto in = test::infer_text("java", kRepo);
    EXPECT_EQ(test::type_at(in, kRepo, "repo ="), "Repo");
    EXPECT_EQ(test::type_at(in, kRepo, "found ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "value ="), "String");
    EXPECT_EQ(test::type_at(in, kRepo, "made ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "chained ="), "String");
    EXPECT_EQ(test::type_at(in, kRepo, "first ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "seen ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "casted ="), "Store");
    // A field read without `this`, declared after the method that reads it.
    EXPECT_EQ(test::type_at(in, kRepo, "held ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "this.store;", 5), "Store");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesJava, LiteralsHaveTheirTypes) {
    const std::string text = "class A {\n  void f() {\n"
                             "    var a = 1; var b = 2L; var c = 1.5; var d = 1.5f;\n"
                             "    var e = \"s\"; var g = 'c'; var h = true; var i = a < 2;\n"
                             "    long wide = 1;\n"
                             "  }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "a ="), "int");
    EXPECT_EQ(test::type_at(in, text, "b ="), "long");
    EXPECT_EQ(test::type_at(in, text, "c ="), "double");
    EXPECT_EQ(test::type_at(in, text, "d ="), "float");
    EXPECT_EQ(test::type_at(in, text, "e ="), "String");
    EXPECT_EQ(test::type_at(in, text, "g ="), "char");
    EXPECT_EQ(test::type_at(in, text, "h ="), "boolean");
    EXPECT_EQ(test::type_at(in, text, "i ="), "boolean");
    EXPECT_EQ(test::type_at(in, text, "wide ="), "long");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesJava, ADeclaredTypeWinsOverTheValueAndBasesAreSearched) {
    const std::string text = "class Animal { Animal self() { return this; } }\n"
                             "class Dog extends Animal { Dog pup() { return this; } }\n"
                             "class A {\n  void f() {\n"
                             "    Animal pet = new Dog();\n"
                             "    var same = pet.self();\n"
                             "    var dog = new Dog();\n"
                             "    var inherited = dog.self();\n"
                             "    var own = dog.pup();\n"
                             "  }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "pet ="), "Animal");
    EXPECT_EQ(test::type_at(in, text, "same ="), "Animal");
    EXPECT_EQ(test::type_at(in, text, "inherited ="), "Animal");
    EXPECT_EQ(test::type_at(in, text, "own ="), "Dog");
}

TEST(TypesJava, UnsupportedConstructsAreUnknown) {
    const std::string text =
        "import other.Base;\n"
        "class Over {\n"
        "  Over pick(int a) { return this; }\n"
        "  String pick(String a) { return a; }\n"
        "}\n"
        "class Child extends Base { }\n"
        "class A {\n"
        "  void f(Over over, Child child, java.util.List<? extends Over> many) {\n"
        "    var overloaded = over.pick(1);\n"
        "    var fromBase = child.inherited();\n"
        "    var wild = many.get(0);\n"
        "    var missing = over.absent;\n"
        "    var none = null;\n"
        "    Runnable r = () -> { var inside = over; };\n"
        "    var lambda = r;\n"
        "  }\n}\n";
    const auto in = test::infer_text("java", text);
    for (const auto* name : {"overloaded =", "fromBase =", "wild =", "missing =", "none ="}) {
        EXPECT_EQ(test::type_at(in, text, name), "<none>") << name;
    }
    EXPECT_EQ(test::type_at(in, text, "inside ="), "Over");
    EXPECT_EQ(test::type_at(in, text, "lambda ="), "Runnable");
}

TEST(TypesJava, ATypeParameterIsNeverTheTypeOfItsName) {
    // A real class named T is declared: a parameter of that name hides it.
    const std::string text =
        "class T { int run() { return 1; } }\n"
        "class Shape { int run() { return 1; } }\n"
        "class Box<T extends Shape> {\n"
        "  T held;\n"
        "  void use(T given) { var ofClass = given.run(); var ofField = held.run(); }\n"
        "}\n"
        "class A {\n"
        "  <T extends Shape> void bounded(T one) { var bounded = one.run(); }\n"
        "  <T> void free(T two) { var free = two.run(); }\n"
        "  void real(T real) { var concrete = real.run(); }\n"
        "}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "given)"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "ofClass ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "ofField ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "one)"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "bounded ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "two)"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "free ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "real)"), "T");
    EXPECT_EQ(test::type_at(in, text, "concrete ="), "int");
}

TEST(TypesJava, ALoopsIterableIsReadBeforeItsVariableExists) {
    const std::string text = "class Store { Store next() { return this; } }\n"
                             "class A {\n"
                             "  Store[] items;\n"
                             "  void f() {\n"
                             "    for (Store items : items) { var inLoop = items; }\n"
                             "    var after = items;\n"
                             "  }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, ": items)", 2), "Store[]"); // the field, not the variable
    EXPECT_EQ(test::type_at(in, text, "inLoop ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "after ="), "Store[]");
}

TEST(TypesJava, AStaticFieldIsOneSlotReadThroughTheClassOrBare) {
    const std::string text = "class Store {}\n"
                             "class A {\n"
                             "  static Store shared = new Store();\n"
                             "  Store own;\n"
                             "  void f(A other) {\n"
                             "    var qualified = A.shared;\n"
                             "    var bare = shared;\n"
                             "    var viaInstance = other.shared;\n"
                             "    var notStatic = A.own;\n"
                             "  }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "qualified ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "bare ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "viaInstance ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "notStatic ="), "<none>");
}

TEST(TypesJava, AnArrayKeepsItsRank) {
    const std::string text = "class Store {}\n"
                             "class A {\n"
                             "  void f(Store[][] grid, Store[] line) {\n"
                             "    var row = grid[0];\n"
                             "    var cell = grid[0][1];\n"
                             "    var one = line[0];\n"
                             "  }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "grid,"), "Store[][]");
    EXPECT_EQ(test::type_at(in, text, "row ="), "Store[]");
    EXPECT_EQ(test::type_at(in, text, "cell ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "one ="), "Store");
}

TEST(TypesJava, ABracketInACommentIsNoDimension) {
    const std::string text = "class Store {}\n"
                             "class A {\n"
                             "  void f(Store[/* [ */] items, Store[/* ][ */][] grid) {\n"
                             "    var one = items[0];\n"
                             "    var row = grid[0];\n"
                             "  }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "items,"), "Store[]");
    EXPECT_EQ(test::type_at(in, text, "one ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "row ="), "Store[]");
}

TEST(TypesJava, AReceiverNothingInTheFileBindsIsUnknown) {
    // `repo` may be a statically imported field, an inherited one, or a
    // class: a class of that name in the file decides nothing.
    const std::string text = "import static other.Holder.repo;\n"
                             "class repo { int get() { return 1; } }\n"
                             "class A extends Base {\n"
                             "  void f() {\n"
                             "    var imported = repo.get();\n"
                             "    var inherited = held.get();\n"
                             "    var elsewhere = Factory.create();\n"
                             "  }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "inherited ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "elsewhere ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "imported ="), "<none>");
}

TEST(TypesJava, AWideFieldDeclarationReadsItsModifierOnce) {
    std::string names;
    for (int i = 0; i < 4000; ++i) {
        names += (i == 0 ? "f" : ", f") + std::to_string(i);
    }
    const std::string text =
        "class Store {}\n"
        "class A {\n  static Store " +
        names +
        ";\n"
        "  void f() { var first = A.f0; var last = A.f3999; var bare = f2000; }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "first ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "last ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "bare ="), "Store");
}

TEST(TypesJava, ParametersAndLocalsShadowFields) {
    const std::string text = "class Store {}\nclass Cache {}\n"
                             "class A {\n"
                             "  Store item;\n"
                             "  void f(Cache item) { var param = item; }\n"
                             "  void g(Object o) {\n"
                             "    if (o instanceof Cache item) { var pattern = item; }\n"
                             "    java.util.function.Function<Cache, Cache> h = item -> item;\n"
                             "    var field = item;\n"
                             "  }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "param ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "pattern ="), "<none>"); // flow-scoped: no type
    EXPECT_EQ(test::type_at(in, text, "-> item", 3), "<none>");
}

TEST(TypesJava, AComponentOfARecordIsNoFieldOfTheClassAroundIt) {
    const std::string text = "class Store {}\nclass Cache {}\n"
                             "class Repo {\n  Store item;\n"
                             "  record Line(Cache item) {\n"
                             "    Line { var compact = item; }\n"
                             "    void f() { var own = item; }\n"
                             "    void g(Store item) { var given = item; }\n"
                             "  }\n"
                             "  void h() { var outer = item; }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "compact ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "own ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "given ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "outer ="), "Store");
}

TEST(TypesJava, ALoopVariableEndsWithItsLoopAndAResourceWithItsBody) {
    const std::string text = "class Store {}\nclass Cache {}\n"
                             "class A {\n"
                             "  Store item;\n"
                             "  void f(Cache[] all) {\n"
                             "    for (Cache item : all) { var looped = item; }\n"
                             "    var afterLoop = item;\n"
                             "    for (Cache item = all[0]; ; ) { var counted = item; }\n"
                             "    var afterFor = item;\n"
                             "  }\n"
                             "  void g() {\n"
                             "    try (Cache item = open()) { var held = item; }\n"
                             "    catch (Exception item) { var caught = item; }\n"
                             "    finally { var last = item; }\n"
                             "    var afterTry = item;\n"
                             "  }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "looped ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "afterLoop ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "counted ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "afterFor ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "held ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "caught ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "last ="), "Store"); // the field: no resource here
    EXPECT_EQ(test::type_at(in, text, "afterTry ="), "Store");
}

TEST(TypesJava, OverloadsThatDisagreeSayNothingOfTheFieldsTheyReturn) {
    const std::string text = "class Store {}\nclass Cache {}\n"
                             "class Repo {\n  Store store; Cache cache;\n"
                             "  Store pick(int id) { return store; }\n"
                             "  Cache pick(String id) { return cache; }\n"
                             "  void f() { var a = store; var b = cache; var c = pick(1); }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "a ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "b ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "c ="), "<none>");
}

TEST(TypesJava, AnAnnotatedTypeParameterIsStillOne) {
    const std::string text = "class Box<@Tag T> { T held; void f() { var x = held; } }\n";
    EXPECT_EQ(test::type_at(test::infer_text("java", text), text, "x ="), "<none>");
}

/// It was read as the field of the class around, and what is called on it as that one's.
TEST(TypesJava, AConstantOfAnInterfaceHidesTheFieldOfTheClassAroundIt) {
    const std::string text = "class Store {}\nclass Cache {}\n"
                             "class Repo {\n  Store item; Store side;\n"
                             "  interface Line {\n"
                             "    Cache item = new Cache(), side = new Cache();\n"
                             "    default void f() { var own = item; var second = side; }\n"
                             "    static void g(Store item) { var given = item; }\n"
                             "  }\n"
                             "  void h() { var outer = item; }\n}\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "own ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "second ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "given ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "outer ="), "Store");
}

TEST(TypesJava, HoverIsSpelledAsTheLanguageIs) {
    const std::string text = "class Store { String get(String key) { return key; } }\n"
                             "class App { Store[] all(int n) { return null; } }\n";
    const auto in = test::infer_text("java", text);
    EXPECT_EQ(test::type_at(in, text, "Store {"), "Class<Store>");
    EXPECT_EQ(test::type_at(in, text, "get("), "(String) -> String");
    EXPECT_EQ(test::type_at(in, text, "all("), "(int) -> Store[]");
}

} // namespace
