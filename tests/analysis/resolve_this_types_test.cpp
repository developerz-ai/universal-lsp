// What a member of a TypeScript or JavaScript class gives when it gives `this`: the object that it
// is read of. `new B().me().run()` runs the `run` of B, though `me` is written in A
// (extract::kSelfType). Asked in one file, with the class below beside the use, and with each
// class in a file of its own, for each has another part of Tier 3 or of the resolver to answer.
#include "one_save.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::Save;

const std::string kAbove = "export class A {\n"
                           "  list() { return [this.far()]; }\n" // of what is told below
                           "  get early() { return this.far(); }\n"
                           "  maybe(x: boolean) { if (x) return null; return this.far(); }\n"
                           "  me() { return this; }\n"
                           "  typed(): this { return this; }\n"
                           "  arrow = () => this;\n"
                           "  get self() { return this; }\n"
                           "  kept = this;\n"
                           "  far() { return this.me(); }\n"
                           "  all() { return [this]; }\n"
                           "  box() { return { it: this }; }\n"
                           "  async later() { return this; }\n"
                           "  two(x: boolean) { if (x) return this; return new A(); }\n"
                           "  owt(x: boolean) { if (x) return new A(); return this; }\n"
                           "  one(x: boolean) { return x ? this : new A(); }\n"
                           "  other(): A { return this; }\n"
                           "  maker() { return () => this; }\n"
                           "  run() {}\n"
                           "}\n"
                           "export class G<T> { held!: T;\n"
                           "  me() { return this; }\n"
                           "  get(): T { return this.held; }\n}\n"
                           "export interface I { me(): this; run(): void }\n";
const std::string kBelow = "export class B extends A { run() {} }\n"
                           "export class C extends A { run() {} go() { this.me().run(); } }\n"
                           "export class H extends G<A> { get(): A { return this.held; } }\n"
                           "export class M extends A {\n"
                           "  up() { return this.me(); }\n"
                           "  get near() { return this.up(); }\n}\n"
                           "export class N extends M { run() {} }\n"
                           "export interface J extends I { run(): void }\n";

/// The members that `from` is certain to call but those that lead there, space-separated.
std::string called(const std::map<std::string, std::string>& files, const std::string& from) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, files);
    std::string out;
    for (const auto& e : g.dump_edges()) {
        const auto member = e.substr(e.rfind(':') + 1);
        if (e.find(":" + from + " -calls[") != std::string::npos &&
            (member.ends_with(".run") || member.ends_with(".get"))) {
            out += (out.empty() ? "" : " ") + member;
        }
    }
    return out;
}

/// The body of `go` and what it calls for certain; empty: nothing, what is left is a guess.
struct ThisCase {
    std::string what;
    std::string body;
    std::string one_file;
    std::string beside; ///< B and `go` in one file, A in another
    std::string apart;  ///< each in its own
};

void PrintTo(const ThisCase& c, std::ostream* out) {
    *out << c.what;
}

ThisCase same(std::string what, std::string body, const std::string& in_all) {
    return {std::move(what), std::move(body), in_all, in_all, in_all};
}

class ThisTypes : public ::testing::TestWithParam<ThisCase> {};

TEST_P(ThisTypes, AreOfTheObjectTheyAreReadOf) {
    const auto& c = GetParam();
    const std::string go =
        "export async function go(b: B, g: G<B>, j: J) { " + c.body + " }\n"; // j: an interface's
    const std::string above = "import { A, G, type I } from './above';\n";
    const std::string below = "import { B, C, H, M, N, type J } from './below';\n";
    EXPECT_EQ(called({{"all.ts", kAbove + kBelow + go}}, "go"), c.one_file) << "in one file";
    EXPECT_EQ(called({{"above.ts", kAbove}, {"use.ts", above + kBelow + go}}, "go"), c.beside)
        << "the class below beside the use";
    EXPECT_EQ(
        called({{"above.ts", kAbove}, {"below.ts", above + kBelow}, {"use.ts", above + below + go}},
               "go"),
        c.apart)
        << "each in its own file";
}

INSTANTIATE_TEST_SUITE_P(
    TypeScript, ThisTypes,
    ::testing::Values(
        same("a method", "new B().me().run();", "B.run"),
        same("one with the type written", "new B().typed().run();", "B.run"),
        same("a getter", "new B().self.run();", "B.run"),
        same("a field", "new B().kept.run();", "B.run"),
        same("what calls another", "new B().far().run();", "B.run"),
        same("several", "new B().me().typed().self.me().run();", "B.run"),
        same("in a variable", "const m = new B().me(); m.run();", "B.run"),
        same("of a parameter", "b.me().run();", "B.run"),
        same("of its own class", "new A().me().run();", "A.run"),
        same("of an interface", "j.me().run();", "J.run"),
        same("an element", "new B().all()[0].run();", "B.run"),
        same("an element that is told later", "new B().list()[0].run();", "B.run"),
        same("a getter that is told later", "new B().early.run();", "B.run"),
        same("this, or nothing", "new B().maybe(true)!.run();", "B.run"),
        same("behind its promise", "(await new B().later()).run();", "B.run"),
        same("by a class between", "new N().up().run();", "N.run"),
        same("by a getter of one between", "new N().near.run();", "N.run"),
        same("of the one between", "new M().up().run();", "A.run"),
        same("below a generic class", "new H().me().get().run();", "A.run H.get"),
        // The object itself, or an A: of a B it may be either.
        same("this, or a new one", "new B().two(true).run();", ""),
        same("a new one, or this", "new B().owt(true).run();", ""),
        same("one or the other", "new B().one(true).run();", ""),
        ThisCase{"either, of an A", "new A().two(true).run();", "A.run", "", ""},
        same("a class written as the type", "new B().other().run();", "A.run"),
        // What no hint can say to another file is a guess there, and never the A.run it was.
        ThisCase{"an arrow in a field", "new B().arrow().run();", "B.run", "", ""},
        ThisCase{"what a function it gives, gives", "new B().maker()().run();", "B.run", "", ""},
        ThisCase{"in an object", "new B().box().it.run();", "B.run", "", ""},
        ThisCase{"what a generic one holds", "g.me().held.run();", "B.run", "", ""}));

TEST(ThisTypes, InTheClassBelowAreOfThatOne) {
    EXPECT_EQ(called({{"all.ts", kAbove + kBelow}}, "C.go"), "C.run");
    EXPECT_EQ(called({{"above.ts", kAbove},
                      {"below.ts", "import { A, G, type I } from './above';\n" + kBelow}},
                     "C.go"),
              "C.run");
}

TEST(ThisTypes, OfJavaScriptAreTheSame) {
    const std::string above = "export class A {\n  constructor() { this.size = 1; }\n"
                              "  me() { return this; }\n"
                              "  /** @returns {this} */\n  told() { return make(); }\n"
                              "  run() {}\n}\n";
    const std::string below = "export class B extends A { run() {} }\n";
    const std::string go = "export function go() { new B().me().run(); }\n"
                           "export function by() { new B().told().run(); }\n";
    const std::string import = "import { A } from './above';\n";
    for (const std::string from : {"go", "by"}) {
        EXPECT_EQ(called({{"all.js", above + below + go}}, from), "B.run") << from;
        EXPECT_EQ(called({{"above.js", above}, {"use.js", import + below + go}}, from), "B.run")
            << from;
        EXPECT_EQ(called({{"above.js", above},
                          {"below.js", import + below},
                          {"use.js", "import { B } from './below';\n" + go}},
                         from),
                  "B.run")
            << from;
    }
}

TEST(ThisTypes, OfAFieldThatAnotherFileWritesAreAGuess) {
    std::map<std::string, std::string> files{
        {"above.js", "export class A { kept = this; run() {} }\n"
                     "export class Other { run() {} }\n"},
        {"use.js", "import { A } from './above';\nexport function go() { new A().kept.run(); }\n"}};
    EXPECT_EQ(called(files, "go"), "A.run");
    files["put.js"] = "import { Other } from './above';\n"
                      "export function put(box) { box.kept = new Other(); }\n";
    EXPECT_EQ(called(files, "go"), "");
}

// Broken code, for no class extends itself: each asks the other what it gives.
TEST(ThisTypes, ThatLeadToEachOtherGiveNothing) {
    const std::string x = "export class X extends Y { a() { return this.b().b(); } run() {} }\n";
    const std::string y = "export class Y extends X { b() { return this.a().a(); } }\n";
    const std::string go = "export function go() { new X().a().run(); }\n";
    EXPECT_EQ(called({{"all.ts", x + y + go}}, "go"), "");
    EXPECT_EQ(called({{"x.ts", "import { Y } from './y';\n" + x},
                      {"y.ts", "import { X } from './x';\n" + y},
                      {"use.ts", "import { X } from './x';\n" + go}},
                     "go"),
              "");
}

// `this` is an object of its class wherever that is asked: it fills what is declared as one.
TEST(ThisTypes, InTheirOwnClassAreAnObjectOfIt) {
    const std::string text =
        "export class A { next: A = this; size = 0;\n"
        "  run() {}\n"
        "  go(all: A[]) { const a: A = this; a.run(); this.next.run(); }\n"
        "  up() { let at: A = this; while (at.size) at = at.next; at.run(); }\n"
        "}\n"
        "export class B extends A { run() {} by() { this.next.run(); } }\n";
    EXPECT_EQ(called({{"all.ts", text}}, "A.go"), "A.run");
    EXPECT_EQ(called({{"all.ts", text}}, "A.up"), "A.run");
    EXPECT_EQ(called({{"all.ts", text}}, "B.by"), "A.run"); // `next` is written to be an A
}

class ThisTypeSaves : public ::testing::TestWithParam<Save> {};

TEST_P(ThisTypeSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(ThisTypeSaves, LeaveWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

Save save(std::string name, const std::string& file, std::string text, std::string_view was,
          std::string_view now) {
    const std::string below = "import { A, G, type I } from './above';\n" + kBelow;
    test::Project files{{"above.ts", kAbove},
                        {"below.ts", below},
                        {"use.ts", "import { B } from './below';\n"
                                   "export function go() { new B().me().typed().run(); }\n"}};
    text.replace(text.find(was), was.size(), now);
    return {.name = std::move(name), .before = std::move(files), .written = {{file, text}}};
}

INSTANTIATE_TEST_SUITE_P(
    OfAnotherFile, ThisTypeSaves,
    ::testing::Values(save("ItGivesANewOne", "above.ts", kAbove, "me() { return this; }",
                           "me() { return new A(); }"),
                      save("ItsTypeIsTheClass", "above.ts", kAbove, "typed(): this", "typed(): A"),
                      save("TheClassBelowHasNoneOfItsOwn", "below.ts",
                           "import { A, G, type I } from './above';\n" + kBelow,
                           "B extends A { run() {} }", "B extends A { }")),
    [](const auto& each) { return each.param.name; });

} // namespace
