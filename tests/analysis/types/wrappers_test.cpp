// Rust: a value taken out of a library type (plugins/rust/plugin.lua `types.wrappers`) keeps
// its type, by `?`, `.await`, a method, a loop, a pattern or the parameter of a closure. And
// what no table may claim: a type of the workspace called `Option` is that type.
#include "../project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

const std::string kManifest = "[package]\nname = \"shop\"\nedition = \"2021\"\n";
const std::string kLib = "pub struct Row { pub total: u32, pub near: Box<Row> }\n"
                         "impl Row {\n"
                         "    pub fn grade(&self) -> u32 { self.total }\n"
                         "    pub fn iter(&self) -> u32 { 1 }\n"
                         "}\n"
                         "pub struct Other;\n"
                         "impl Other { pub fn grade(&self) -> u8 { 1 } }\n"
                         "pub async fn load() -> Row { todo!() }\n"
                         "pub fn sync_load() -> Row { todo!() }\n"
                         "pub async fn try_load() -> Result<Row, String> { todo!() }\n"
                         "pub fn maybe() -> Option<Row> { None }\n"
                         "pub fn all() -> Vec<Row> { vec![] }\n"
                         "pub mod db { pub async fn open() -> crate::Row { todo!() } }\n"
                         "pub struct Hold { pub row: Row }\n"
                         "impl Hold { pub fn open() -> Hold { todo!() } }\n"
                         "pub struct Copied;\n"
                         "impl Clone for Copied { fn clone(&self) -> Self { Copied } }\n"
                         "pub trait Port { fn grade(&self); }\n";

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// The edges of `caller`, one a line, each without the caller.
std::string calls(const std::string& body, const std::string& before = {}) {
    const auto found = edges({{"Cargo.toml", kManifest},
                              {"src/lib.rs", kLib},
                              {"src/main.rs", "use shop::*;\n" + before + body}});
    std::istringstream lines(found);
    std::string out;
    const std::string caller = "src/main.rs:caller ";
    for (std::string line; std::getline(lines, line);) {
        if (line.starts_with(caller) && line.find("grade") != std::string::npos) {
            out += line.substr(caller.size()) + "\n";
        }
    }
    return out;
}

const std::string kCertain = "-calls[resolved]-> src/lib.rs:Row::grade\n";

struct Shape {
    std::string name;
    std::string text;
    std::string before = {};
};

void PrintTo(const Shape& s, std::ostream* out) {
    *out << s.name;
}

std::string shape_name(const ::testing::TestParamInfo<Shape>& info) {
    return info.param.name;
}

class HandedOn : public ::testing::TestWithParam<Shape> {};

TEST_P(HandedOn, IsWhatTheTypeHolds) {
    EXPECT_EQ(calls(GetParam().text, GetParam().before), kCertain) << GetParam().text;
}

INSTANTIATE_TEST_SUITE_P(
    Rust, HandedOn,
    ::testing::Values(
        Shape{"Await", "async fn caller() { let r = load().await; r.grade(); }\n"},
        Shape{"AwaitInAChain", "async fn caller() { load().await.grade(); }\n"},
        Shape{"AwaitThroughAModule", "async fn caller() { let r = db::open().await; r.grade(); }\n",
              "use shop::db;\n"},
        Shape{"AwaitOfOwn", "async fn own() -> Row { todo!() }\n"
                            "async fn caller() { let r = own().await; r.grade(); }\n"},
        Shape{"AwaitQuestion", "async fn caller() -> Result<(), String> {\n"
                               "    let r = try_load().await?; r.grade(); Ok(())\n}\n"},
        Shape{"AwaitExpect",
              "async fn caller() { let r = try_load().await.expect(\"row\"); r.grade(); }\n"},
        Shape{"Unwrap", "fn caller() { let r = maybe().unwrap(); r.grade(); }\n"},
        Shape{"UnwrapOrDefault",
              "fn caller() { let r = maybe().unwrap_or_default(); r.grade(); }\n"},
        Shape{"AsRef", "fn caller() { let r = maybe().as_ref().unwrap(); r.grade(); }\n"},
        Shape{"OkOr", "fn caller() -> Result<(), u8> {\n"
                      "    let r = maybe().ok_or(1)?; r.grade(); Ok(())\n}\n"},
        Shape{"LetElse", "fn caller() { let Some(r) = maybe() else { return }; r.grade(); }\n"},
        Shape{"LetOkElse", "async fn caller() {\n"
                           "    let Ok(r) = try_load().await else { return }; r.grade();\n}\n"},
        Shape{"IfLet", "fn caller() { if let Some(r) = maybe() { r.grade(); } }\n"},
        Shape{"IfLetRef", "fn caller() { if let Some(ref r) = maybe() { r.grade(); } }\n"},
        Shape{"IfLetPath", "fn caller() { if let Option::Some(r) = maybe() { r.grade(); } }\n"},
        Shape{"WhileLet", "fn caller() { while let Some(mut r) = maybe() { r.grade(); } }\n"},
        Shape{"Match", "fn caller() { match maybe() { Some(r) => { r.grade(); } None => {} } }\n"},
        Shape{"MatchGuard",
              "fn caller() { match maybe() { Some(r) if r.grade() > 1 => {} _ => {} } }\n"},
        Shape{"For", "fn caller() { for r in all() { r.grade(); } }\n"},
        Shape{"ForRef", "fn caller() { for r in &all() { r.grade(); } }\n"},
        Shape{"ForIter", "fn caller() { for r in all().iter().rev() { r.grade(); } }\n"},
        Shape{"ForEnumerate",
              "fn caller() { for (_, r) in all().iter().enumerate() { r.grade(); } }\n"},
        Shape{"Index", "fn caller() { let v = all(); v[0].grade(); }\n"},
        Shape{"First", "fn caller() { let r = all().first().unwrap(); r.grade(); }\n"},
        Shape{"SliceParameter", "fn caller(v: &[Row]) { for r in v { r.grade(); } }\n"},
        Shape{"ArrayParameter", "fn caller(v: [Row; 2]) { v[0].grade(); }\n"},
        Shape{"MapValue", "fn caller(m: HashMap<String, Row>) { m.get(\"a\").unwrap().grade(); }\n",
              "use std::collections::HashMap;\n"},
        Shape{"MapLoop", "fn caller(m: HashMap<String, Row>) { for (_, r) in &m { r.grade(); } }\n",
              "use std::collections::HashMap;\n"},
        Shape{"Closure", "fn caller() { all().iter().map(|r| r.grade()).count(); }\n"},
        Shape{"OptionMap", "fn caller() { maybe().map(|r| r.grade()); }\n"},
        Shape{"ClosureThroughAGuard",
              "fn caller(all: &RefCell<Vec<Row>>) {\n"
              "    all.borrow_mut().retain(|r| r.grade() > 1);\n}\n",
              "use std::cell::RefCell;\n"},
        Shape{"ClosureThroughABox", "fn caller(r: Box<Option<Row>>) { r.map(|r| r.grade()); }\n"},
        Shape{"Arc", "fn caller(r: std::sync::Arc<Row>) { r.grade(); }\n"},
        Shape{"ArcNew", "fn caller() { let r = Arc::new(sync_load()); r.grade(); }\n",
              "use std::sync::Arc;\n"},
        Shape{"ArcNewOfAPath", "fn caller() { let r = Arc::new(Hold::open().row); r.grade(); }\n",
              "use std::sync::Arc;\n"},
        Shape{"ArcNewOfAwait",
              "async fn caller() { let r = Arc::new(load().await).clone(); r.grade(); }\n",
              "use std::sync::Arc;\n"},
        Shape{"ArcClone", "fn caller(a: Arc<Row>) { let r = Arc::clone(&a); r.grade(); }\n",
              "use std::sync::Arc;\n"},
        Shape{"BoxInAField", "fn caller(r: &Row) { r.near.grade(); }\n"},
        Shape{"Mutable", "fn caller(r: &mut Row) { r.grade(); }\n"},
        Shape{"Lock", "fn caller(m: Arc<Mutex<Row>>) { let r = m.lock().unwrap(); r.grade(); }\n",
              "use std::sync::{Arc, Mutex};\n"},
        Shape{"AsyncLock", "async fn caller(m: Arc<Mutex<Row>>) { m.lock().await.grade(); }\n",
              "use std::sync::Arc;\nuse tokio::sync::Mutex;\n"},
        Shape{"Clone", "fn caller() { let r = sync_load(); let s = r.clone(); s.grade(); }\n"},
        Shape{"Extractor", "async fn caller(State(r): State<Row>) { r.grade(); }\n",
              "use axum::extract::State;\n"},
        Shape{"AliasOfResult",
              "fn read() -> Outcome<Row> { todo!() }\n"
              "fn caller() { let r = read().unwrap(); r.grade(); }\n",
              "type Outcome<T> = std::result::Result<T, String>;\n"},
        Shape{"AliasCalledResult",
              "fn read() -> Result<Row> { todo!() }\n"
              "fn caller() -> Result<()> { let r = read()?; r.grade(); Ok(()) }\n",
              "type Result<T> = std::result::Result<T, String>;\n"},
        // What another `impl` says of an `Arc` is not what an `Arc` is.
        Shape{"AnArcBesideAForwardingImpl", "fn caller(a: Arc<Row>) { a.grade(); }\n",
              "use std::sync::Arc;\ntrait Show { fn show(&self); }\n"
              "impl<T: Show> Show for Arc<T> { fn show(&self) {} }\n"},
        Shape{"AnArcMadeBesideAnImpl",
              "fn caller() { let r = Arc::new(sync_load()); r.grade(); }\n",
              "use std::sync::Arc;\ntrait Show { fn show(&self); }\n"
              "impl Show for Arc<Other> { fn show(&self) {} }\n"},
        // The file's own, whichever of the two stands first.
        Shape{"AnOwnStateBelowItsImpl", "fn caller(s: State<Other>) { s.take().grade(); }\n",
              "impl<T> State<T> { fn take(&self) -> Row { todo!() } }\n"
              "struct State<T> { held: T }\n"},
        Shape{"ThroughSeveral", "fn caller(r: Arc<Box<Rc<Row>>>) { r.near.grade(); }\n",
              "use std::rc::Rc;\nuse std::sync::Arc;\n"},
        Shape{"LocksInALock",
              "fn caller(m: Arc<Mutex<RwLock<Row>>>) {\n"
              "    m.lock().unwrap().read().unwrap().grade();\n}\n",
              "use std::sync::{Arc, Mutex, RwLock};\n"},
        Shape{"BoxedFuture", "async fn caller(f: BoxFuture<'static, Row>) { f.await.grade(); }\n",
              "use futures::future::BoxFuture;\n"}),
    shape_name);

class NotHandedOn : public ::testing::TestWithParam<Shape> {};

TEST_P(NotHandedOn, IsNeverCertain) {
    EXPECT_EQ(calls(GetParam().text, GetParam().before).find(kCertain), std::string::npos)
        << calls(GetParam().text, GetParam().before);
}

INSTANTIATE_TEST_SUITE_P(
    Rust, NotHandedOn,
    ::testing::Values(
        // The workspace's own type of the name, declared here or in the library beside it.
        Shape{"AnOwnOption", "fn caller(o: Option<Row>) { let r = o.unwrap(); r.grade(); }\n",
              "pub struct Option<T> { held: T }\n"
              "impl<T> Option<T> { fn unwrap(self) -> Other { Other } }\n"},
        Shape{"AnOwnArcMethod", "fn caller(a: Arc<Row>) { a.grade(); }\n",
              "use std::sync::Arc;\nimpl Port for Arc<Row> { fn grade(&self) {} }\n"},
        // An `impl` for one `Arc`, or one `Codec`, is not another's: `pick` is `Mine`'s here, and
        // that of `Codec<Other>` is in another file.
        Shape{"AnotherArcsMethod", "fn caller(a: Arc<Mine>) { let r = a.pick(); r.grade(); }\n",
              "use std::sync::Arc;\ntrait Pick { fn pick(&self) -> Row; }\n"
              "impl Pick for Arc<Row> { fn pick(&self) -> Row { todo!() } }\n"
              "struct Mine;\nimpl Mine { fn pick(&self) -> Other { Other } }\n"},
        Shape{"AnotherCodecsMethod", "fn caller(c: Codec<Other>) { c.pick().grade(); }\n",
              "struct Codec<T> { held: T }\n"
              "impl Codec<Row> { fn pick(&self) -> Row { todo!() } }\n"},
        // What the wrapper does itself is not what it holds: `Row::iter`, a slice's.
        Shape{"TheOther", "fn caller(e: Result<Other, Row>) { if let Ok(r) = e { r.grade(); } }\n"},
        Shape{"TheError",
              "fn caller(e: Result<Other, Row>) { if let Err(r) = e { r.grade(); } }\n"},
        Shape{"AShadow", "fn caller(o: Option<Row>, r: Other) {\n"
                         "    if let Some(r) = o {} r.grade();\n}\n"},
        Shape{"AClosureOfNoMethodInIt",
              "fn caller(r: Box<Option<Row>>) { r.weigh(|r| r.grade()); }\n"},
        Shape{"NotAwaited", "fn caller() { let r = load(); r.grade(); }\n"},
        Shape{"NotUnwrapped", "fn caller() { let r = maybe(); r.grade(); }\n"},
        Shape{"ASwappedAlias", "fn caller(s: Swapped<Row, Other>) { s.unwrap().grade(); }\n",
              "type Swapped<E, T> = std::result::Result<T, E>;\n"},
        Shape{"AParameterOfTheItem", "fn caller<Row>(o: Option<Row>) { o.unwrap().grade(); }\n"},
        Shape{"TheTuplesOtherPart",
              "fn caller() { for (r, _) in all().iter().enumerate() { r.grade(); } }\n"}),
    shape_name);

TEST(Wrappers, APartOfAListIsAList) {
    const auto found =
        edges({{"Cargo.toml", kManifest},
               {"src/lib.rs", kLib},
               {"src/main.rs", "use shop::*;\n"
                               "fn caller(v: Vec<Row>) { v[1..].iter(); v[0].iter(); }\n"
                               "fn part(v: Vec<Row>) { v[1..].iter(); }\n"}});
    EXPECT_NE(found.find("src/main.rs:caller -calls[resolved]-> src/lib.rs:Row::iter\n"),
              std::string::npos)
        << found;
    EXPECT_EQ(found.find("src/main.rs:part -calls[resolved]-> src/lib.rs:Row::iter\n"),
              std::string::npos)
        << found;
}

// A type of the workspace is never the library's of that name, whichever file declares it: what
// its own `unwrap` and `grade` say counts, and where they say nothing, nothing is certain.
TEST(Wrappers, ATypeOfTheWorkspaceIsItself) {
    const std::string own = "use crate::{Other, Row};\n"
                            "pub struct Option<T> { pub held: T }\n"
                            "impl<T> Option<T> { pub fn unwrap(self) -> Other { Other } }\n"
                            "pub struct State<T> { pub held: T }\n"
                            "impl<T> State<T> { pub fn grade(&self) -> u8 { 1 } }\n"
                            "pub struct Json<T> { pub held: T }\n"
                            "pub fn found() -> Option<Row> { todo!() }\n";
    const auto found =
        edges({{"Cargo.toml", kManifest},
               {"src/lib.rs", kLib + "pub mod own;\n"},
               {"src/own.rs", own},
               {"src/main.rs", "use shop::Row;\nuse shop::own::{found, Json, Option, State};\n"
                               "fn called(o: Option<Row>) { o.unwrap().grade(); }\n"
                               "fn given() { found().unwrap().grade(); }\n"
                               "fn through(s: State<Row>) { s.grade(); }\n"
                               "fn without(j: Json<Row>) { j.grade(); }\n"}});
    for (const auto* line : {"src/main.rs:called -calls[resolved]-> src/lib.rs:Other::grade\n",
                             "src/main.rs:given -calls[resolved]-> src/lib.rs:Other::grade\n",
                             "src/main.rs:through -calls[resolved]-> src/own.rs:State::grade\n"}) {
        EXPECT_NE(found.find(line), std::string::npos) << line << found;
    }
    EXPECT_EQ(found.find(" -calls[resolved]-> src/lib.rs:Row::grade\n"), std::string::npos)
        << found;
}

// The same in a language that sees by package, and in one that sees by import.
TEST(Wrappers, AClassOfTheWorkspaceIsItself) {
    const std::string row = "class Row { int grade() { return 1; } }\n";
    const std::string other = "class Other { int grade() { return 2; } }\n";
    const auto java =
        edges({{"Row.java", row},
               {"Other.java", other},
               {"Optional.java", "class Optional<T> { Other get() { return new Other(); } }\n"},
               {"Use.java", "class Use { void a(Optional<Row> x) { x.get().grade(); } }\n"}});
    EXPECT_NE(java.find("Use.java:Use.a -calls[resolved]-> Other.java:Other.grade\n"),
              std::string::npos)
        << java;
    EXPECT_EQ(java.find("-calls[resolved]-> Row.java:Row.grade"), std::string::npos) << java;
    const auto python = edges(
        {{"row.py",
          "class Row:\n    def grade(self): pass\n\nclass Other:\n    def grade(self): pass\n"},
         {"own.py", "from row import Other\n\nclass Task:\n"
                    "    def result(self) -> Other: pass\n"},
         {"use.py", "from row import Row\nfrom own import Task\n\n"
                    "def a(x: Task[Row]):\n    x.result().grade()\n"}});
    EXPECT_NE(python.find("use.py:a -calls[resolved]-> row.py:Other.grade\n"), std::string::npos)
        << python;
    EXPECT_EQ(python.find("-calls[resolved]-> row.py:Row.grade"), std::string::npos) << python;
}

// A function is given what the method gives it at that place: C#'s second one of `GroupBy` a key.
TEST(Wrappers, AFunctionAtAnotherPlaceIsNotGivenTheElement) {
    const auto found = edges(
        {{"Row.cs", "public class Owner { public int Grade() => 2; }\n"
                    "public class Row { public Owner Of; public int Grade() => 1; }\n"},
         {"Use.cs", "using System.Linq;\nusing System.Collections.Generic;\nclass Use {\n"
                    "  void A(List<Row> x) { x.GroupBy(r => r.Of, (o, all) => o.Grade()); }\n"
                    "  void B(List<Row> x) { x.GroupBy(r => r.Grade(), (o, all) => 1); }\n"
                    "  void C(List<Row> x) { x.ToDictionary(r => 1, r => r.Grade()); }\n}\n"}});
    const std::string row = " -calls[resolved]-> Row.cs:Row.Grade\n";
    EXPECT_EQ(found.find("Use.cs:Use.A" + row), std::string::npos) << found;
    EXPECT_NE(found.find("Use.cs:Use.B" + row), std::string::npos) << found;
    EXPECT_NE(found.find("Use.cs:Use.C" + row), std::string::npos) << found;
}

// `foreach (Shapes.Circle c in shapes)` casts each one: `c` is what is written, or not known.
TEST(Wrappers, ALoopsDeclaredTypeIsNotTheElements) {
    const auto loop = [](const std::string& type) {
        return edges(
            {{"Shapes.cs", "namespace Shapes;\npublic class Shape { public void Draw() {} }\n"
                           "public class Circle : Shape { public new void Draw() {} }\n"
                           "public class Ring<T> : Shape { public new void Draw() {} }\n"},
             {"Use.cs", "using System.Collections.Generic;\nclass Use {\n"
                        "  void Run(List<Shapes.Shape> all) { foreach (" +
                            type + " c in all) { c.Draw(); } }\n}\n"}});
    };
    const auto draws = [](const std::string& of) {
        return "Use.cs:Use.Run -calls[resolved]-> Shapes.cs:Shapes." + of + ".Draw\n";
    };
    EXPECT_NE(loop("var").find(draws("Shape")), std::string::npos) << loop("var");
    const auto cast = loop("Shapes.Circle");
    EXPECT_NE(cast.find(draws("Circle")), std::string::npos) << cast;
    EXPECT_EQ(cast.find(draws("Shape")), std::string::npos) << cast;
    const auto applied = loop("Shapes.Ring<int>");
    EXPECT_EQ(applied.find(draws("Shape")), std::string::npos) << applied;
}

// `Arc`'s own, whatever the type in it has.
TEST(Wrappers, TheClonesOfAnArcAreNotOfWhatItHolds) {
    const auto found =
        edges({{"Cargo.toml", kManifest},
               {"src/lib.rs", kLib},
               {"src/main.rs", "use shop::*;\nuse std::sync::Arc;\n"
                               "fn caller(c: Copied) { let a = Arc::new(c); a.clone(); }\n"
                               "fn itself(c: Copied) { c.clone(); }\n"}});
    EXPECT_EQ(found.find("src/main.rs:caller -calls[resolved]-> src/lib.rs:Copied::clone\n"),
              std::string::npos)
        << found;
    EXPECT_NE(found.find("src/main.rs:itself -calls[resolved]-> src/lib.rs:Copied::clone\n"),
              std::string::npos)
        << found;
}

// What a trait's method gives of `Self` is of the type it is called on, not the trait.
TEST(Wrappers, SelfInATraitIsTheTypeItIsCalledOn) {
    const auto found =
        edges({{"Cargo.toml", kManifest},
               {"src/lib.rs", "pub mod shapes;\npub mod circle;\n"},
               {"src/shapes.rs", "pub trait Shape: Sized {\n    fn draw(&self) {}\n"
                                 "    fn scaled(self) -> Self { self }\n"
                                 "    fn maybe(self) -> Option<Self> { None }\n"
                                 "    fn both(&self, other: Self) { other.draw(); }\n"
                                 "    fn again(&self) { self.draw(); }\n}\n"},
               {"src/circle.rs", "use crate::shapes::Shape;\npub struct Circle;\n"
                                 "impl Shape for Circle { fn draw(&self) {} }\n"},
               {"src/main.rs", "use shop::circle::Circle;\nuse shop::shapes::Shape;\n"
                               "fn one(c: Circle) { c.scaled().draw(); }\n"
                               "fn two(c: Circle) { c.maybe().unwrap().draw(); }\n"}});
    const std::string of_trait = " -calls[resolved]-> src/shapes.rs:Shape::draw\n";
    EXPECT_NE(found.find("src/main.rs:one -calls[resolved]-> src/circle.rs:Circle::draw\n"),
              std::string::npos)
        << found;
    EXPECT_EQ(found.find("src/main.rs:one" + of_trait), std::string::npos) << found;
    EXPECT_EQ(found.find("src/main.rs:two" + of_trait), std::string::npos) << found;
    EXPECT_NE(found.find("src/shapes.rs:Shape::both" + of_trait), std::string::npos) << found;
    EXPECT_NE(found.find("src/shapes.rs:Shape::again" + of_trait), std::string::npos) << found;
}

// What an `async` function returns is awaited in it: a step of the path, by its name.
TEST(Wrappers, AnAsyncFunctionReturnsWhatAnotherFileSays) {
    const auto f = test::extract("javascript", "import { make } from './row.js';\n"
                                               "export async function load() { return make(); }\n");
    const auto def = test::find_def(f, "load");
    EXPECT_EQ(f.str(f.defs.type[def]), "Promise<make(),'await>");
}

TEST(Wrappers, ACycleOfAliasesEnds) {
    EXPECT_EQ(calls("fn caller(a: A<Row>) { a.unwrap().grade(); }\n",
                    "type A<T> = B<T>;\ntype B<T> = A<T>;\n")
                  .find("resolved"),
              std::string::npos);
    // What reads as what it holds is asked for a member it has not, and holds itself: no
    // program, but what stands in an editor on the way to one.
    for (const std::string loop :
         {"type Loop = Arc<Loop>;\n", "type Loop = Box<Other>;\ntype Other = Box<Loop>;\n"}) {
        EXPECT_EQ(calls("fn caller(l: Loop) { l.near.grade(); l.open().grade(); }\n",
                        "use std::sync::Arc;\n" + loop)
                      .find("resolved"),
                  std::string::npos)
            << loop;
    }
}

} // namespace
