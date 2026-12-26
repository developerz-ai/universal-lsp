// Rust (plugins/rust/plugin.lua `types`): annotated lets, parameters,
// results and fields, struct expressions, the methods and associated
// functions of an `impl`, `Self` and `self` — and what must stay unknown:
// number literals, macros. What a library type holds: wrappers_test.cpp.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

const std::string kRepo =
    "struct Store { name: String, hits: u32 }\n"
    "impl Store {\n"
    "    pub fn new(name: &str) -> Self { Store { name: name.to_string(), hits: 0 } }\n"
    "    fn get(&self, key: &str) -> &str { key }\n"
    "    fn next(&mut self) -> Store { Self::new(\"n\") }\n"
    "    fn own(&self) -> &Store { self }\n"
    "}\n"
    "struct Repo { store: Store }\n"
    "impl Repo {\n"
    "    fn find(&self, id: &str) -> &Store { &self.store }\n"
    "}\n"
    "fn make() -> Repo { Repo { store: Store::new(\"a\") } }\n"
    "fn main() {\n"
    "    let repo = make();\n"
    "    let found = repo.find(\"a\");\n"
    "    let value = found.get(\"k\");\n"
    "    let made = Store::new(\"m\");\n"
    "    let built = Store { name: String::new(), hits: 1 };\n"
    "    let hits = built.hits;\n"
    "    let mut declared: Store = made.next();\n"
    "    let chained = repo.find(\"b\").own().get(\"x\");\n"
    "    let borrowed = &built;\n"
    "    let text = \"s\";\n"
    "    let flag = true;\n"
    "}\n";

TEST(TypesRust, AnnotationsImplsSelfAndStructExpressions) {
    const auto in = test::infer_text("rust", kRepo);
    EXPECT_EQ(test::type_at(in, kRepo, "repo ="), "Repo");
    EXPECT_EQ(test::type_at(in, kRepo, "found ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "value ="), "str");
    EXPECT_EQ(test::type_at(in, kRepo, "made ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "built ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "hits ="), "u32");
    EXPECT_EQ(test::type_at(in, kRepo, "declared:"), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "chained ="), "str");
    EXPECT_EQ(test::type_at(in, kRepo, "borrowed ="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "text ="), "str");
    EXPECT_EQ(test::type_at(in, kRepo, "flag ="), "bool");
    EXPECT_EQ(test::type_at(in, kRepo, "self.store }", 5), "Store");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesRust, AnArgumentNeverBindsTheInstance) {
    const std::string text = "struct A {}\nstruct B {}\n"
                             "impl A {\n"
                             "    fn pick<T>(&self, first: T, second: B) -> T { first }\n"
                             "    fn of(first: B) -> B { first }\n"
                             "}\n"
                             "fn f(a: A, b: B) {\n"
                             "    let picked = a.pick(B {}, b);\n"
                             "    let associated = A::of(B {});\n"
                             "    let through_instance = a.of;\n"
                             "}\n";
    const auto in = test::infer_text("rust", text);
    EXPECT_EQ(test::type_at(in, text, "picked ="), "B");
    EXPECT_EQ(test::type_at(in, text, "associated ="), "B");
    EXPECT_EQ(test::type_at(in, text, "through_instance ="), "<none>");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesRust, UnsupportedConstructsAreUnknown) {
    const std::string text =
        "struct Store {}\n"
        "impl Store { fn get(&self) -> Store { Store {} } }\n"
        "trait Finder { fn find(&self) -> Store; }\n"
        "fn open() -> Result<Store, Error> { todo!() }\n"
        "fn f(opt: Option<Store>, finder: &dyn Finder, store: Store) -> Result<(), Error> {\n"
        "    let number = 1;\n"
        "    let ratio = 1.5;\n"
        "    let tried = open()?;\n"
        "    let wrapped = opt.unwrap();\n"
        "    let dynamic = finder.find();\n"
        "    let listed = vec![store];\n"
        "    let tail = { Store {} };\n"
        "    let cloned = tail.clone();\n"
        "    let (left, right) = pair();\n"
        "    let both = left;\n"
        "    Ok(())\n"
        "}\n";
    const auto in = test::infer_text("rust", text);
    for (const auto* name : {"number =", "ratio =", "tried =", "wrapped =", "listed =", "tail =",
                             "cloned =", "both ="}) {
        EXPECT_EQ(test::type_at(in, text, name), "<none>") << name;
    }
    EXPECT_EQ(test::type_at(in, text, "dynamic ="), "Store") << "by the trait";
    EXPECT_EQ(test::type_at(in, text, "opt:"), "Option<Store>");
}

TEST(TypesRust, AnAsyncFunctionGivesItsResultWhenAwaited) {
    const std::string text = "struct Store {}\n"
                             "async fn load() -> Store { Store {} }\n"
                             "pub async fn open() -> Store { Store {} }\n"
                             "async fn f() {\n"
                             "    let future = load();\n"
                             "    let public = open();\n"
                             "    let awaited = load().await;\n"
                             "}\n";
    const auto in = test::infer_text("rust", text);
    EXPECT_EQ(test::type_at(in, text, "future ="), "Future<Store>");
    EXPECT_EQ(test::type_at(in, text, "public ="), "Future<Store>");
    EXPECT_EQ(test::type_at(in, text, "awaited ="), "Store");
}

TEST(TypesRust, ATypeParameterIsNeverTheTypeOfItsName) {
    // A real struct named T is declared: a parameter of that name hides it.
    const std::string text = "struct T {}\nimpl T { fn run(&self) -> bool { true } }\n"
                             "trait Shape { fn run(&self) -> bool; }\n"
                             "struct Bx<T: Shape> { held: T }\n"
                             "impl<T> Bx<T> { fn get(&self, given: T) { let of_impl = given.run(); "
                             "let of_field = self.held.run(); } }\n"
                             "fn bounded<T: Shape>(one: T) { let bounded = one.run(); }\n"
                             "fn free<T>(two: T) where T: Shape { let free = two.run(); }\n"
                             "fn real(real: T) { let concrete = real.run(); }\n";
    const auto in = test::infer_text("rust", text);
    EXPECT_EQ(test::type_at(in, text, "given:"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "of_impl ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "of_field ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "one:"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "bounded ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "two:"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "free ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "real:"), "T");
    EXPECT_EQ(test::type_at(in, text, "concrete ="), "bool");
}

TEST(TypesRust, PatternsShadowAndNeverReadTheOuterName) {
    const std::string text = "struct A {}\nstruct B {}\n"
                             "fn f(opt: Option<B>, items: Vec<B>) {\n"
                             "    let v = A {};\n"
                             "    if let Some(v) = opt { let inner = v; }\n"
                             "    let x = A {};\n"
                             "    { let x = B {}; let nested = x; }\n"
                             "    let after = x;\n"
                             "    let x = B {};\n"
                             "    let rebound = x;\n"
                             "    let call = |x: A| x;\n"
                             "    for x in items { let looped = x; }\n"
                             "}\n";
    const auto in = test::infer_text("rust", text);
    EXPECT_EQ(test::type_at(in, text, "inner ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "nested ="), "B");
    EXPECT_EQ(test::type_at(in, text, "after ="), "A");
    EXPECT_EQ(test::type_at(in, text, "rebound ="), "B");
    EXPECT_EQ(test::type_at(in, text, "looped ="), "<none>");
}

TEST(TypesRust, APatternsNamesEndWhereThePatternDoes) {
    const std::string text =
        "struct A {}\nstruct B {}\n"
        "fn f(opt: Option<B>, items: Vec<B>) {\n"
        "    let x = A {};\n"
        "    for x in items { let in_loop = x; }\n"
        "    let after_for = x;\n"
        "    if let Some(x) = opt { let in_if = x; } else { let in_else = x; }\n"
        "    let after_if = x;\n"
        "    while let Some(x) = next() { let in_while = x; }\n"
        "    let after_while = x;\n"
        "    match opt { Some(x) => { let in_arm = x; } None => { let other_arm = x; } }\n"
        "    let after_match = x;\n"
        "    for y in x.iter() { }\n"
        "    if let Some(x) = x.get() { }\n"
        "}\n";
    const auto in = test::infer_text("rust", text);
    for (const auto* name : {"in_loop =", "in_if =", "in_while =", "in_arm ="}) {
        EXPECT_EQ(test::type_at(in, text, name), "<none>") << name;
    }
    for (const auto* name : {"after_for =", "in_else =", "after_if =", "after_while =",
                             "other_arm =", "after_match ="}) {
        EXPECT_EQ(test::type_at(in, text, name), "A") << name;
    }
    // What is matched is read before the pattern's names exist.
    EXPECT_EQ(test::type_at(in, text, "x.iter()"), "A");
    EXPECT_EQ(test::type_at(in, text, "x.get()"), "A");
}

TEST(TypesRust, ModulesKeepSameNamedTypesApart) {
    const std::string text =
        "mod a { pub struct Store {} impl Store { pub fn get(&self) -> bool { true } } }\n"
        "mod b { pub struct Store {} impl Store { pub fn put(&self) -> char { 'c' } }\n"
        "    fn f(s: Store) { let own = s.put(); let other = s.get(); } }\n";
    const auto in = test::infer_text("rust", text);
    EXPECT_EQ(test::type_at(in, text, "own ="), "char");
    EXPECT_EQ(test::type_at(in, text, "other ="), "<none>");
}

TEST(TypesRust, HoverIsSpelledAsTheLanguageIs) {
    const std::string text = "struct Store;\n"
                             "impl Store { fn get(&self, key: String) -> Store { Store } }\n"
                             "fn all(n: i32) -> Vec<Store> { Vec::new() }\n";
    const auto in = test::infer_text("rust", text);
    EXPECT_EQ(test::type_at(in, text, "Store;"), "Store");
    EXPECT_EQ(test::type_at(in, text, "get("), "fn(String) -> Store");
    EXPECT_EQ(test::type_at(in, text, "all("), "fn(i32) -> Vec<Store>");
}

} // namespace
