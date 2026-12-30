// TypeScript's types that no name says: `{ scene: Scene }` where it is written, `App["scene"]`,
// `ReturnType<typeof make>`. Their members are definitions (`create.scene`), and a value of one
// has them and the types they have (types/unnamed_types.hpp, resolve/in_place.hpp).
#include "analysis/extract/type_hints.hpp"
#include "one_save.hpp"
#include "override_edges.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::Save;

const std::string kScene = "export class Scene { move(by: number) { return by; } }\n"
                           "export class Other { move(by: number) { return by; } }\n";

const std::string kApp =
    "import { Other, Scene } from './scene';\n"
    "export function create(name: string): { scene: Scene; deep: { scene: Scene } } {\n"
    "  throw name;\n}\n"
    "export async function load(): Promise<{ scene: Scene }> { throw 0; }\n"
    "export function rows(): { scene: Scene }[] { return []; }\n"
    "export function both(a: { scene: Other }, b: (p: { scene: Scene }) => void): void {}\n"
    "export function free<T>(one: T): { scene: T } { throw 0; }\n"
    "export type Callback<P> = (props: { by: number; scene: Scene; own: P }) => void;\n"
    "export type State = Readonly<{ scene: Scene; drag: { scene: Scene } }>;\n"
    "export type Host = { scene: App['scene']; made: ReturnType<typeof create>;\n"
    "  app: InstanceType<typeof App>; move: App['go'] };\n"
    "export type Either = { kind: 'a'; scene: Scene } | { kind: 'b'; scene: Other };\n"
    "export class App {\n  scene: Scene = new Scene();\n  parts?: { scene: Scene };\n"
    "  go(by: number): Scene { return this.scene; }\n}\n";

struct Use {
    std::string what;
    std::string text; // of use.ts, behind its imports
    std::string expected;
    std::string to;

    friend void PrintTo(const Use& use, std::ostream* out) { *out << use.what; }
};

/// Whether the call of `move` in `text` is that of a `Scene`.
Use moves(std::string what, std::string text, std::string expected = "certain") {
    return {.what = std::move(what),
            .text = std::move(text),
            .expected = std::move(expected),
            .to = "scene.ts:Scene.move"};
}

/// Whether what `text` reads is `to`.
Use reads(std::string what, std::string text, std::string to, std::string expected = "certain") {
    return {.what = std::move(what),
            .text = std::move(text),
            .expected = std::move(expected),
            .to = std::move(to)};
}

/// How sure the uses in `use.ts` of `to` are: "certain", "candidate" or "none".
std::string used(const Files& files, const std::string& to) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, files);
    std::string found = "none";
    for (const auto& e : g.dump_edges()) {
        if (!e.starts_with("use.ts") || !e.ends_with("-> " + to) ||
            e.find(" -contains[") != std::string::npos) {
            continue;
        }
        const bool guess = e.find("_candidate[") != std::string::npos ||
                           e.find("[heuristic]") != std::string::npos;
        found = guess && found != "certain" ? "candidate" : "certain";
    }
    return found;
}

// A path stands behind the place, and its names may have digits.
TEST(PlaceOfAType, IsReadNoFurtherThanItsNumbers) {
    for (const std::string behind : {"", " scene2()", " 7", ">"}) {
        const auto after = extract::in_place("{}:+9:16" + behind);
        EXPECT_EQ(after.from, 9) << behind;
        EXPECT_EQ(after.length, 16U) << behind;
        const auto before = extract::in_place(extract::spelled_in_place(-300, 7) + behind);
        EXPECT_EQ(before.from, -300) << behind;
        EXPECT_EQ(before.length, 7U) << behind;
    }
}

class InPlace : public ::testing::TestWithParam<Use> {};

TEST_P(InPlace, AValueHasTheMembersThatAreWritten) {
    const auto& use = GetParam();
    const Files files{{"scene.ts", kScene},
                      {"app.ts", kApp},
                      {"use.ts", "import { App, both, create, free, load, rows } from './app';\n"
                                 "import type { Callback, Either, Host, State } from './app';\n"
                                 "import { Other, Scene } from './scene';\n" +
                                     use.text}};
    EXPECT_EQ(used(files, use.to), use.expected) << use.what << "\n" << test::edges_of(files);
}

INSTANTIATE_TEST_SUITE_P(
    OfTheSameFile, InPlace,
    ::testing::Values(
        moves("a parameter", "export function f(p: { scene: Scene }) { p.scene.move(1); }\n"),
        moves("one that is taken apart",
              "export const f = ({ scene }: { scene: Scene }) => { scene.move(1); };\n"),
        moves("under another name",
              "export const f = ({ scene: s }: { scene: Scene }) => { s.move(1); };\n"),
        moves("a variable", "const v: { scene: Scene } = null!;\nv.scene.move(1);\n"),
        moves("a member that may be missing",
              "export function f(p: { scene?: Scene }) { p.scene?.move(1); }\n"),
        moves("one in another",
              "export function f(p: { a: { scene: Scene } }) { p.a.scene.move(1); }\n"),
        moves("a list of them", "export function f(all: { scene: Scene }[]) { for (const p of all) "
                                "p.scene.move(1); }\n"),
        moves("what a function gives", "function make(): { scene: Scene } { throw 0; }\n"
                                       "const { scene } = make();\nscene.move(1);\n"),
        moves("what its method gives",
              "export function f(p: { get(): Scene }) { p.get().move(1); }\n"),
        moves("a member of a class",
              "export class K { held!: { scene: Scene };\n  f() { this.held.scene.move(1); } }\n"),
        moves("part of it",
              "export function f(p: Partial<{ scene: Scene }>) { p.scene!.move(1); }\n"),
        moves("behind an alias of it", "type P = Readonly<{ scene: Scene }>;\n"
                                       "export function f(p: P) { p.scene.move(1); }\n"),
        reads("the member itself", "export function f(p: { depth: number }) { return p.depth; }\n",
              "use.ts:f.depth"),
        reads("a key that is taken", "export const f = ({ depth }: { depth: number }) => depth;\n",
              "use.ts:f.depth"),
        reads("its method", "export function f(p: { go(): void }) { p.go(); }\n", "use.ts:f.go")));

INSTANTIATE_TEST_SUITE_P(
    OfAnotherFile, InPlace,
    ::testing::Values(
        moves("what a function gives", "create('x').scene.move(1);\n"),
        moves("taken apart", "const { scene } = create('x');\nscene.move(1);\n"),
        moves("one in another", "create('x').deep.scene.move(1);\n"),
        moves("a promise of it",
              "export async function f() { const { scene } = await load(); scene.move(1); }\n"),
        moves("one of a list", "rows()[0].scene.move(1);\n"),
        moves("each of a list", "rows().forEach((row) => row.scene.move(1));\n"),
        moves("a member of a class", "export function f(a: App) { a.parts!.scene.move(1); }\n"),
        moves("what a callback is called with",
              "export const f: Callback<number> = ({ by, scene }) => { scene.move(by); };\n"),
        moves("of two in one signature", "both(null!, (p) => p.scene.move(1));\n"),
        moves("behind an alias", "export function f(s: State) { s.scene.move(1); }\n"),
        moves("in one behind an alias", "export function f(s: State) { s.drag.scene.move(1); }\n"),
        reads("the member itself", "export const x = create('x').deep;\n", "app.ts:create.deep")));

INSTANTIATE_TEST_SUITE_P(
    OfAnotherType, InPlace,
    ::testing::Values(
        moves("a member", "export function f(s: App['scene']) { s.move(1); }\n"),
        moves("the member that has one", "export function f(h: Host) { h.scene.move(1); }\n"),
        moves("a member of a member",
              "export function f(s: Host['app']['scene']) { s.move(1); }\n"),
        moves("a member of one in place",
              "export function f(s: { scene: Scene }['scene']) { s.move(1); }\n"),
        moves("what a function returns",
              "export function f(m: ReturnType<typeof create>) { m.scene.move(1); }\n"),
        moves("what one of the file returns",
              "function own(): Scene { throw 0; }\n"
              "export function f(s: ReturnType<typeof own>) { s.move(1); }\n"),
        moves("what one further down returns",
              "export function f(s: ReturnType<typeof own>) { s.move(1); }\n"
              "function own(): Scene { throw 0; }\n"),
        moves("what one returns, in a member",
              "export function f(h: Host) { h.made.scene.move(1); }\n"),
        moves("behind its promise",
              "export async function f(m: ReturnType<typeof load>) { (await m).scene.move(1); }\n"),
        moves("an object of a class",
              "export function f(a: InstanceType<typeof App>) { a.scene.move(1); }\n"),
        moves("one in a member", "export function f(h: Host) { h.app.scene.move(1); }\n"),
        moves("by its alias", "type S = App['scene'];\nexport function f(s: S) { s.move(1); }\n")));

// What another file made by a call of a third one's function: that one says what it is.
TEST(MadeElsewhere, AValueHasTheTypeOfTheCall) {
    const std::string made = "import { again, make, ring } from './make';\n"
                             "export const scene = make();\n"
                             "export class Kept { scene = make(); }\n"
                             "export function third() { return again(); }\n"
                             "export const round = ring();\n"
                             "export const some = (flag: boolean) => flag ? make() : ring();\n";
    const auto sure = [&](const std::string& text) {
        const Files files{
            {"scene.ts", kScene},
            {"make.ts", "import { Scene } from './scene';\nimport { back } from './back';\n"
                        "export function make(): Scene { return new Scene(); }\n"
                        "export function again() { return make(); }\n"
                        "export function ring() { return back(); }\n"},
            {"back.ts", "import { ring } from './make';\n"
                        "export function back() { return ring(); }\n"},
            {"made.ts", made},
            {"use.ts", "import { Kept, round, scene, some, third } from './made';\n" + text}};
        return used(files, "scene.ts:Scene.move");
    };
    EXPECT_EQ(sure("scene.move(1);\n"), "certain");
    EXPECT_EQ(sure("new Kept().scene.move(1);\n"), "certain");
    EXPECT_EQ(sure("third().move(1);\n"), "certain");
    EXPECT_EQ(sure("round.move(1);\n"), "candidate"); // it leads to itself
    EXPECT_EQ(sure("some(true).move(1);\n"), "candidate");
}

INSTANTIATE_TEST_SUITE_P(
    NothingIsSaid, InPlace,
    ::testing::Values(
        moves("what the call decides", "free(new Other()).scene.move(1);\n", "candidate"),
        moves("a parameter of the function",
              "function own<T>(p: { scene: T }): { scene: T } { return p; }\n"
              "own({ scene: new Scene() }).scene.toString();\n"
              "own({ scene: new Other() }).scene.move(1);\n",
              "candidate"),
        moves("one of two types", "export function f(e: Either) { e.scene.move(1); }\n",
              "candidate"),
        moves("a member that is a function", "export function f(g: App['go']) { g.move(1); }\n",
              "candidate"),
        moves("what a variable holds returns",
              "export function f(create: any, m: ReturnType<typeof create>) { m.scene.move(1); }\n",
              "candidate"),
        moves("a member of the type beside it",
              "export function f(a: { scene: Other }, b: { by: Scene }) { a.scene.move(1); }\n",
              "none")));

// What is written in place, another file reads: its hint counts from the name of what says it.
class InPlaceSaves : public ::testing::TestWithParam<Save> {};

TEST_P(InPlaceSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(InPlaceSaves, LeaveWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

Save save(std::string name, const std::string& use, const std::string& was,
          const std::string& now) {
    test::Project files{{"scene.ts", kScene},
                        {"app.ts", kApp},
                        {"use.ts", "import { create, rows, type App, type Callback, type Host }\n"
                                   "  from './app';\n" +
                                       use}};
    auto text = files.at("app.ts");
    const auto at = text.find(was);
    EXPECT_NE(at, std::string::npos) << name << ": " << was;
    text.replace(at, was.size(), now);
    return {.name = std::move(name), .before = std::move(files), .written = {{"app.ts", text}}};
}

const std::string kTaken = "const { scene } = create('x');\nscene.move(1);\n";

INSTANTIATE_TEST_SUITE_P(
    OfAnotherFile, InPlaceSaves,
    ::testing::Values(
        save("AMemberHasAnotherType", kTaken, "): { scene: Scene; deep", "): { scene: Other; deep"),
        save("AMemberHasAnotherName", kTaken, "): { scene: Scene; deep", "): { stage: Scene; deep"),
        save("ItIsNoLongerInPlace", kTaken, "): { scene: Scene; deep: { scene: Scene } }",
             "): Other"),
        save("AnotherTypeStandsBeforeIt", kTaken, "(name: string): { scene: Scene;",
             "(name: { scene: Other }): { scene: Other;"),
        save("OneOfAList", "rows()[0].scene.move(1);\n", "rows(): { scene: Scene }",
             "rows(): { scene: Other }"),
        save("WhatACallbackIsCalledWith",
             "export const f: Callback<number> = ({ scene }) => { scene.move(1); };\n",
             "by: number; scene: Scene", "by: number; scene: Other"),
        save("WhatTheFunctionReturns", "export function f(h: Host) { h.made.scene.move(1); }\n",
             "): { scene: Scene; deep", "): { scene: Other; deep"),
        save("TheTypeItIsAMemberOf", "export function f(h: Host) { h.scene.move(1); }\n",
             "  scene: Scene = new Scene();", "  scene: Other = new Other();")),
    [](const auto& each) { return each.param.name; });

// Each of these reads its type of a third file, and calls something of its own what the member is
// called: such a name of a function's is taken for one of its body, which no other file sees.
const std::string kMake =
    "import { Other, Scene } from './scene';\n"
    "export function make(): Scene { throw 0; }\n"
    "export function create(): { by: number; scene: Scene } { throw 0; }\n"
    "export function body() { const at: { scene: Scene } = JSON.parse(''); return at; }\n"
    "export class App {\n  scene: Scene = new Scene();\n"
    "  constructor(readonly deps: { by: number; scene: Scene }) {}\n"
    "  build(): { scene: Scene } { throw 0; }\n}\n"
    "export const kept = create();\n"
    "declare global { interface Window { scene: Scene; inner: { scene: Scene } } }\n";
const std::string kHeld =
    "import { App, create, make } from './make';\n"
    "export const scene = make();\n"
    "export type Host = { made: ReturnType<typeof make>; placed: ReturnType<typeof create>;\n"
    "  app: InstanceType<typeof App>; scene: App['scene'] };\n";

Save third(std::string name, const std::string& use, const std::string& was,
           const std::string& now) {
    auto text = kMake;
    const auto at = text.find(was);
    EXPECT_NE(at, std::string::npos) << name << ": " << was;
    text.replace(at, was.size(), now);
    return {.name = std::move(name),
            .before = {{"scene.ts", kScene},
                       {"make.ts", kMake},
                       {"held.ts", kHeld},
                       {"use.ts", "import type { Host } from './held';\n"
                                  "declare const h: Host;\n" +
                                      use}},
            .written = {{"make.ts", text}}};
}

const std::string kMove = "scene.move(1);\n";

INSTANTIATE_TEST_SUITE_P(
    OfAThirdFile, InPlaceSaves,
    ::testing::Values(
        third("WhatTheHelperReturns", "import { scene } from './held';\n" + kMove, "make(): Scene",
              "make(): Other"),
        third("WhatTheFunctionOfATypeReturns", "const { made: scene } = h;\n" + kMove,
              "make(): Scene", "make(): Other"),
        third("AMemberOfWhatTheFunctionOfATypeReturns", "const { scene } = h.placed;\n" + kMove,
              "by: number; scene: Scene } {", "by: number; scene: Other } {"),
        third("AMemberOfTheInstance", "const { scene } = h.app;\n" + kMove,
              "  scene: Scene = new Scene();", "  scene: Other = new Other();"),
        third("TheMemberATypeIs", "const { scene } = h;\n" + kMove, "  scene: Scene = new Scene();",
              "  scene: Other = new Other();"),
        third("AMemberOfWhatAMethodReturns", "const { scene } = h.app.build();\n" + kMove,
              "build(): { scene: Scene", "build(): { scene: Other"),
        third("AMemberOfWhatTheConstructorTakes", "const { scene } = h.app.deps;\n" + kMove,
              "deps: { by: number; scene: Scene", "deps: { by: number; scene: Other"),
        third("AMemberOfWhatABodyDeclares",
              "import { body } from './make';\nconst { scene } = body();\n" + kMove,
              "at: { scene: Scene", "at: { scene: Other"),
        // The hint of `kept` says the place: no reader asks for `create`.
        third("AMemberOfWhatAValueWasMadeWith",
              "import { kept } from './make';\nkept.scene.move(1);\n",
              "create(): { by: number; scene: Scene", "create(): { by: number; scene: Other"),
        third("AMemberOfWindow", "const { scene } = window;\n" + kMove, "Window { scene: Scene",
              "Window { scene: Other"),
        third("AMemberOfOneOfWindow", "const { scene } = window.inner;\n" + kMove,
              "inner: { scene: Scene", "inner: { scene: Other")),
    [](const auto& each) { return each.param.name; });

} // namespace
