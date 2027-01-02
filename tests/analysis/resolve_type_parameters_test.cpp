// Type parameters (extract/type_parameters.cpp): `T` inside `Box<T>` is never
// the workspace's own type `T`. Nor is it the type of any value there (types/doubts.hpp): it is
// what each caller makes of it.
#include "edge_cases.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;

std::string edges(const std::map<std::string, std::string>& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& edge) {
    EXPECT_NE(found.find(edge + "\n"), std::string::npos) << edge << "\n" << found;
}

void expect_no_type(const std::string& found, const std::string& type) {
    EXPECT_EQ(found.find("references[resolved]-> " + type), std::string::npos) << found;
    EXPECT_EQ(found.find("calls[heuristic]"), std::string::npos) << found;
}

TEST(TypeParameters, Java) {
    const std::string t = "package a;\nclass T { void go() {} }\n";
    const auto found = edges({{"a/T.java", t},
                              {"a/Box.java", "package a;\nclass Box<T> { T item;\n"
                                             "  void f(T x) { x.go(); item.go(); } }\n"},
                              {"a/F.java", "package a;\nclass F {\n"
                                           "  <@Ok T extends Box> T f(T x) { return x; } }\n"}});
    expect_no_type(found, "a/T.java:T\n");
    expect(found, "a/F.java:F.f -references[resolved]-> a/Box.java:Box");
    // After the method the name is the class again.
    expect(edges({{"a/T.java", t},
                  {"a/F.java", "package a;\nclass F { <T> void f(T x) {}\n  void g(T x) {} }\n"}}),
           "a/F.java:F.g -references[resolved]-> a/T.java:T");
}

TEST(TypeParameters, Go) {
    const auto found =
        edges({{"go.mod", "module ex.com/m\n"},
               {"t.go", "package m\n\ntype T struct{}\n\nfunc (t T) Go() {}\n"},
               {"box.go", "package m\n\ntype Box[K comparable, T any] struct{ item T }\n\n"
                          "func F[K, T any](x T) { x.Go() }\n\n"
                          "func (b *Box[K, T]) M(x T) { x.Go() }\n\n"
                          "func (/* receiver */ b Box[K, T]) N(x T) { x.Go() }\n\n"
                          "func (b * /* to */ ( /* a */ Box[K, T])) P(x T) { x.Go() }\n"}});
    for (const auto* method : {"M", "N", "P"}) {
        // `P` alone: the parenthesized receiver is not qualified, its T still declared.
        EXPECT_EQ(found.find(std::string(method) + " -references[resolved]-> t.go:T\n"),
                  std::string::npos)
            << found;
    }
    expect(found, "t.go:T.Go -references[resolved]-> t.go:T");
    EXPECT_EQ(found.find("box.go:F -references[resolved]-> t.go:T\n"), std::string::npos) << found;
    EXPECT_EQ(found.find("box.go:Box.item -references"), std::string::npos) << found;
}

TEST(TypeParameters, CSharp) {
    const auto found =
        edges({{"t.cs", "namespace A; public class T { public void Go() {} }\n"},
               {"box.cs", "namespace A; public class Box<T> where T : new() {\n"
                          "  T item; void F(T x) { x.Go(); } void G<S>(S s) {} }\n"}});
    expect_no_type(found, "t.cs:A.T\n");
}

TEST(TypeParameters, TypeScript) {
    const auto found = edges({{"t.ts", "export class T { go() {} }\n"},
                              {"box.ts", "import { T } from './t';\n"
                                         "export class Box<T> { item: T; f(x: T) { x.go(); } }\n"
                                         "export function g<T>(x: T) { x.go(); }\n"
                                         "export function h(x: T) { x.go(); }\n"}});
    EXPECT_EQ(found.find("calls[heuristic]"), std::string::npos) << found;
    EXPECT_EQ(found.find("box.ts:g -references"), std::string::npos) << found;
    EXPECT_EQ(found.find("box.ts:Box.item -references"), std::string::npos) << found;
    expect(found, "box.ts:h -references[resolved]-> t.ts:T");
    expect(found, "box.ts:h -calls[resolved]-> t.ts:T.go");
}

TEST(TypeParameters, Kotlin) {
    const auto found =
        edges({{"T.kt", "package a\nclass T { fun go() {} }\n"},
               {"Box.kt", "package a\nclass Box<T>(val item: T) { fun f(x: T) { x.go() } }\n"
                          "fun <T> g(x: T) { x.go() }\n"}});
    expect_no_type(found, "T.kt:T\n");
}

TEST(TypeParameters, Rust) {
    const auto found = edges({{"src/t.rs", "pub struct T;\nimpl T { pub fn new() -> T { T }\n"
                                           "  pub fn go(&self) {} }\n"},
                              {"src/lib.rs", "mod t;\nuse t::T;\npub struct Box<T> { item: T }\n"
                                             "fn g<T: Default>(x: T) { x.go(); T::new(); }\n"
                                             "fn h() { T::new(); }\n"}});
    EXPECT_EQ(found.find("src/lib.rs:g -references"), std::string::npos) << found;
    EXPECT_EQ(found.find("src/lib.rs:g -calls[resolved]"), std::string::npos) << found;
    EXPECT_EQ(found.find("src/lib.rs:g -calls[heuristic]"), std::string::npos) << found;
    EXPECT_EQ(found.find("src/lib.rs:Box::item -references"), std::string::npos) << found;
    expect(found, "src/lib.rs:h -calls[resolved]-> src/t.rs:T::new");
    const auto of_enum =
        edges({{"src/t.rs", "pub struct T;\nimpl T { pub fn go(&self) {} }\n"},
               {"src/lib.rs", "mod t;\nuse t::T;\npub enum Either<T> { Left(T) }\n"
                              "impl<T> Either<T> { fn get(&self) -> T { loop {} }\n"
                              "  fn on(&self, x: T) { x.go(); } }\n"
                              "fn f(e: Either<u8>) { e.get().go(); }\n"}});
    EXPECT_EQ(of_enum.find("calls[resolved]-> src/t.rs:T::go"), std::string::npos) << of_enum;
    EXPECT_EQ(of_enum.find("calls[heuristic]-> src/t.rs:T::go"), std::string::npos) << of_enum;
}

TEST(TypeParameters, Python) {
    const auto found = edges({{"t.py", "class T:\n    def go(self): ...\n"},
                              {"box.py", "from t import T\n\n\ndef f[K, T](x: T):\n    x.go()\n\n\n"
                                         "def g(x: T):\n    x.go()\n"}});
    EXPECT_EQ(found.find("box.py:f -"), found.find("box.py:f -calls_candidate")) << found;
    expect(found, "box.py:g -calls[resolved]-> t.py:T.go");
    // The arguments of `list[T]` declare nothing.
    expect(edges({{"t.py", "class T: ...\n"},
                  {"u.py", "from t import T\n\n\ndef g(x: list[T]): ...\n"}}),
           "u.py:g -references[resolved]-> t.py:T");
}

// A list nested in another's bound declares its own names, over the type it is in.
TEST(TypeParameters, AListInABoundIsAList) {
    const auto found = edges({{"u.ts", "export class U { go() {} }\n"},
                              {"a.ts", "import { U } from './u';\n"
                                       "export type A<T extends <U>(x: U) => U> = T;\n"
                                       "export function h(x: U) { x.go(); }\n"}});
    EXPECT_EQ(found.find("a.ts:A -references"), std::string::npos) << found;
    expect(found, "a.ts:h -references[resolved]-> u.ts:U");
}

// `type Box[T] = ...` declares T over the alias, the left `Box[T]` included.
TEST(TypeParameters, PythonTypeAlias) {
    const auto found = edges({{"t.py", "class T: ...\n"},
                              {"u.py", "from t import T\n\ntype Box[T] = list[T]\n"
                                       "type Same = list[T]\n"}});
    EXPECT_EQ(found.find("u.py:Box -references"), std::string::npos) << found;
    expect(found, "u.py:Same -references[resolved]-> t.py:T");
}

// What an alias is made of are the bases it has, and one of its own parameters is none of them:
// `Props` in it is not the interface beside it.
TEST(TypeParameters, WhatATypeIsMadeOf) {
    const std::string props = "export interface Props { title: string }\n"
                              "export interface Named { name: string }\n";
    for (const std::string alias :
         {"type Row<Props> = Props;", "type Row<Props> = Props & { key: string };",
          "type Row<Props> = { key: string } & Props;", "type Row<Props> = Partial<Props>;",
          "type Row<Props> = Omit<Props, 'key'> & { key: string };",
          "interface Row<Props> extends Partial<Props> {}"}) {
        const auto here = edges({{"a.ts", props + alias + "\n"}});
        EXPECT_EQ(here.find("-> a.ts:Props\n"), std::string::npos) << alias << "\n" << here;
        const auto there = edges(
            {{"props.ts", props}, {"a.ts", "import { Props } from './props';\n" + alias + "\n"}});
        EXPECT_EQ(there.find("a.ts:Row -"), std::string::npos) << alias << "\n" << there;
    }
    // What stands beside a parameter is a base, and after the alias the name is the interface.
    const auto beside = edges({{"a.ts", props + "type Row<Props> = Props & Named;\n"
                                                "type Own = Props & Named;\n"}});
    expect(beside, "a.ts:Row -extends[resolved]-> a.ts:Named");
    expect(beside, "a.ts:Own -extends[resolved]-> a.ts:Props");
    // A class extends a value, and no parameter of it is one.
    expect(edges({{"a.ts", "class Base {}\nclass Row<Base> extends Base {}\n"}}),
           "a.ts:Row -extends[resolved]-> a.ts:Base");
}

// Every type has the trait: the struct that is called as the parameter no more than another.
TEST(TypeParameters, ATraitForEveryType) {
    const auto found = edges({{"src/lib.rs", "pub trait Shop {}\npub struct T;\npub struct Till;\n"
                                             "impl<T> Shop for T {}\nimpl Shop for Till {}\n"}});
    EXPECT_EQ(found.find("src/lib.rs:T -"), std::string::npos) << found;
    expect(found, "src/lib.rs:Till -extends[resolved]-> src/lib.rs:Shop");
}

/// The bound of a parameter is a type like any other.
TEST(TypeParameters, ABoundIsStillRead) {
    expect(edges({{"a.swift", "protocol Shape {}\nclass Box<T: Shape> { var item: T? }\n"}}),
           "a.swift:Box -references[resolved]-> a.swift:Shape");
    expect(edges({{"a.kt", "interface Shape\nclass Box<T : Shape>(val item: T)\n"}}),
           "a.kt:Box -references[resolved]-> a.kt:Shape");
    expect(edges({{"a.ts", "interface Shape {}\nclass Box<T extends Shape> { item?: T }\n"}}),
           "a.ts:Box -references[resolved]-> a.ts:Shape");
    expect(edges({{"Box.java", "interface Shape {}\nclass Box<T extends Shape> { T item; }\n"}}),
           "Box.java:Box -references[resolved]-> Box.java:Shape");
}

class ValuesOfATypeParameter : public ::testing::TestWithParam<test::EdgeCase> {};

TEST_P(ValuesOfATypeParameter, HaveTheTypeThatTheCallerGives) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `go` calls `run` of what `of`, a function of any type below it, gives for an Other; the
/// function above it has asked for a Store.
test::EdgeCase below(const char* language, const std::string& file, const std::string& text,
                     const std::string& to) {
    return {language, {{file, text}}, file + ":go", file + ":" + to, "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    OfAFunctionBelow, ValuesOfATypeParameter,
    ::testing::Values(
        below("TypeScript", "a.ts",
              "class Store { run() {} }\nclass Other { run() {} }\n"
              "function by() { of(new Store()).run(); }\n"
              "function go() { of(new Other()).run(); }\n"
              "function of<T>(x: T): T { return x; }\n",
              "Other.run"),
        below("Python", "a.py",
              "class Store:\n    def run(self):\n        return 1\n\n\n"
              "class Other:\n    def run(self):\n        return 2\n\n\n"
              "def by():\n    of(Store()).run()\n\n\ndef go():\n    of(Other()).run()\n\n\n"
              "def of[T](x: T) -> T:\n    return x\n",
              "Other.run"),
        below("Rust", "a.rs",
              "struct Store; impl Store { fn run(&self) {} }\n"
              "struct Other; impl Other { fn run(&self) {} }\n"
              "fn by() { of(Store {}).run() }\nfn go() { of(Other {}).run() }\n"
              "fn of<T>(x: T) -> T { x }\n",
              "Other::run"),
        below("Swift", "a.swift",
              "class Store { func run() {} }\nclass Other { func run() {} }\n"
              "func by() { of(Store()).run() }\nfunc go() { of(Other()).run() }\n"
              "func of<T>(_ x: T) -> T { return x }\n",
              "Other.run")));

const std::string kClasses = "export class Store { run() {} }\nexport class Other { run() {} }\n";

/// `go` calls the `run` of a `T` that is an Other for it, beside `made`, where a Store stands too.
test::EdgeCase given(const char* what, const std::string& made, const std::string& go,
                     const std::string& to, const std::string& expected) {
    return {what,
            {{"a.ts", kClasses + made + "export function go(b: Box<Other>) { " + go + " }\n"}},
            "a.ts:go",
            "a.ts:" + to,
            expected};
}

const std::string kOneOrTheOther =
    "export class Box<T> { constructor(public held: T) {}\n"
    "  take(n: number) { if (n) return this.held; return new Store(); } }\n";
const std::string kListOfEither =
    "export class Box<T> { constructor(public held: T) {}\n"
    "  take(n: number) { if (n) return [this.held]; return [new Store()]; } }\n";
const std::string kHandedWithIt = "function same<S>(a: S, b: S): S { return a; }\n"
                                  "export class Box<T> { constructor(public held: T) {}\n"
                                  "  take() { same<unknown>(this.held, new Store()); } }\n";
const std::string kWritten =
    "export class Box<T> { held: T;\n  constructor(h: T) { this.held = h; }\n"
    "  empty(): T { const none: T = null!; return none; }\n"
    "  take() { const made: T = JSON.parse(''); this.held = made; } }\n";
const std::string kOfEither = "export type Box<T> = T;\n"
                              "export function take<T>(a: T, n: number) {\n"
                              "  if (n === 1) return [a];\n  return [new Store()];\n}\n";

INSTANTIATE_TEST_SUITE_P(
    BesideAStore, ValuesOfATypeParameter,
    ::testing::Values(
        given("what the class holds", kOneOrTheOther, "b.held.run();", "Other.run", "certain"),
        given("one or the other", kOneOrTheOther, "b.take(1).run();", "Store.run", "candidate"),
        given("in a list of one or the other", kListOfEither, "b.take(1)[0].run();", "Store.run",
              "candidate"),
        given("what a class holds that gives such a list", kListOfEither, "b.held.run();",
              "Store.run", "candidate"),
        given("handed on beside one", kHandedWithIt, "b.held.run();", "Store.run", "candidate"),
        given("what is written to it", kWritten, "b.held.run();", "Other.run", "certain"),
        given("a list that a function gives", kOfEither, "take(new Other(), 1)[0].run();",
              "Store.run", "candidate")));

// `T z = null;` says no more of `T` than any other value does.
TEST(ValuesOfATypeParameter, AreWhatTheFieldSaysBesideANull) {
    const test::EdgeCase c{
        "Java",
        {{"Box.java", "class Store { void run() {} }\n"
                      "class Other { void run() {} }\n"
                      "class Box<T> { T held;\n"
                      "  T none() { T z = null; return z; } }\n"
                      "class Use { void go(Box<Other> b) { b.held.run(); } }\n"}},
        "Box.java:Use.go",
        "Box.java:Other.run",
        "certain"};
    EXPECT_EQ(test::edge(c), c.expected);
}

/// A class `T` that has a `go`, and `text` in the same file.
std::string made(const std::string& file, const std::string& cls, const std::string& text) {
    return edges({{file, cls + text}});
}

/// Neither the class nor what it has is for certain of what the function or type `f` of `found`
/// makes.
void expect_none_made(const std::string& found, const std::string& f) {
    for (const std::string kind : {"calls", "instantiates"}) {
        EXPECT_EQ(found.find(f + " -" + kind + "[resolved]"), std::string::npos) << found;
    }
}

TEST(TypeParameters, WhatOneMakesIsOfNoClassOfItsName) {
    const auto go =
        made("t.go", "package m\n\ntype T struct{}\n\nfunc (t T) Go() {}\n\n",
             "func F[T any](y int) { x := T(y); x.Go() }\n\nfunc G[T any]() { x := T{}; x.Go() }"
             "\n\nfunc H() { x := T{}; x.Go() }\n");
    expect_none_made(go, "t.go:F");
    expect_none_made(go, "t.go:G");
    expect(go, "t.go:H -instantiates[resolved]-> t.go:T");
    const auto swift =
        made("t.swift", "class T { init() {}\n  func go() {} }\n",
             "func f<T>() { let x = T(); x.go() }\nclass Box<T> { func f() { T().go() } }\n"
             "func h() { let x = T(); x.go() }\n");
    expect_none_made(swift, "t.swift:f");
    expect_none_made(swift, "t.swift:Box.f");
    expect(swift, "t.swift:h -calls[resolved]-> t.swift:T.go");
    const auto csharp = made(
        "t.cs", "class T { public void Go() {} }\n",
        "class Box<T> where T : new() { void F() { var x = new T(); x.Go(); new T().Go(); } }\n"
        "class Col { void H() { var x = new T(); x.Go(); } }\n");
    expect_none_made(csharp, "t.cs:Box.F");
    expect(csharp, "t.cs:Col.H -instantiates[resolved]-> t.cs:T");
}

// There a class is a value, and a type parameter is none.
TEST(TypeParameters, WhatIsMadeIsTheClassWhereValuesHaveTheirOwnNames) {
    const auto script =
        made("t.ts", "class T { go() {} }\n", "function f<T>() { return new T(); }\n");
    expect(script, "t.ts:f -instantiates[resolved]-> t.ts:T");
    const auto rust = made("src/lib.rs", "struct T(u8);\n", "fn f<U, T>() { let x = T(1); }\n");
    expect(rust, "src/lib.rs:f -calls[resolved]-> src/lib.rs:T");
}

} // namespace
