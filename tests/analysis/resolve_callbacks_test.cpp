// `app.get("/", (c) => c.text("x"))`: a function that is written where one is called for takes
// what is said there: `c` is what `get` calls the function given to it with. No word at `c` says
// so (types/expected.cpp, resolve/function_types.hpp). Where two signatures that the call may
// mean say two things, or one that nobody can read, the parameter has no type.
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

const std::string kCtx = "export class Req { param(k: string) { return k; } }\n"
                         "export class Ctx { get req(): Req { return new Req(); }\n"
                         "  text(s: string) { return s; } }\n"
                         "export class Other { text(s: string) { return s; } }\n";

const std::string kTypes =
    "import type { Ctx, Other } from './ctx';\n"
    "export type Next = () => Promise<void>;\n"
    "export type Handler<E = any, P extends string = any> = (c: Ctx, next: Next) => string;\n"
    "export type Middleware = (c: Ctx, next: Next) => Promise<void>;\n"
    "export type Another = (c: Other) => void;\n"
    "export type H<E = any, P extends string = any> = Handler<E, P> | Middleware;\n"
    "export type Either = Handler | Another;\n"
    "export type Same = Middleware;\n"
    "export interface Routes<E> {\n"
    "  (handler: H<E>): void;\n"
    "  (...handlers: [H<E>, H<E>]): void;\n"
    "  <P extends string>(path: P, handler: H<E, P>): void;\n"
    "  <P extends string>(path: P, ...handlers: [H<E, P>, H<E, P>]): void;\n"
    "  (path: string, ...handlers: H<E>[]): void;\n"
    "}\n"
    "export interface Torn { (name: 'a', h: Handler): void; (name: 'b', h: Another): void }\n"
    "export interface Listen<T> { (listener: (e: T) => unknown, all?: any[]): void }\n"
    "export interface Tool { run: Handler; stop?: ((c: Ctx) => void) | undefined }\n";

const std::string kApp =
    "import type { Ctx, Other } from './ctx';\n"
    "import type { Another, Either, H, Handler, Listen, Middleware, Routes, Same, Tool, Torn }\n"
    "  from './types';\n"
    "export class App {\n"
    "  constructor(boot?: (c: Ctx) => void) {}\n"
    "  get!: Routes<any>;\n  torn!: Torn;\n  failed?: (c: Ctx) => void;\n  missed?: Handler;\n"
    "  readonly changed: Listen<Ctx>;\n  readonly many: Listen<Ctx[]>;\n"
    "  readonly raw: Listen;\n"
    "  get gone(): Listen<Ctx> { return this.changed; }\n"
    "  on(name: string, done: (c: Ctx) => void): void {}\n"
    "  use(h: Same): this { return this; }\n"
    "  map(f: (c: Ctx, i: number) => void): void {}\n"
    "  either(h: Either): void {}\n"
    "  pick(name: string, h: (c: Ctx) => void): void;\n"
    "  pick(name: number, h: (c: Ctx) => void): void;\n"
    "  pick(name: any, h: any): void {}\n"
    "  tell(name: string, h: (c: Ctx) => void): void;\n"
    "  tell(name: number, h: (c: Other) => void): void;\n"
    "  tell(name: any, h: any): void {}\n"
    "}\n"
    "export function stream(c: Ctx, cb: (s: Ctx) => Promise<void>,\n"
    "  failed?: (e: Error, s: Ctx) => void) {}\n"
    "export const serve = (cb: (c: Ctx) => void) => {};\n"
    "export function each<T>(all: T[], f: (x: T) => void) {}\n"
    "export function bound<T extends Ctx>(one: T, f: (x: T) => void) {}\n"
    "export function wrap(h: H): H { return h; }\n"
    "export function boot(tool: Tool): void {}\n"
    "export function guard(...all: [string, ...Handler[]]): void {}\n"
    "export function mix(...all: [...Another[], Handler]): void {}\n";

/// How sure the one use in `use.ts` of `to` is: "certain", "candidate" or "none".
std::string used(const Files& files, const std::string& to) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, files);
    std::string found = "none";
    for (const auto& e : g.dump_edges()) {
        if (e.starts_with("use.ts") && e.ends_with("-> " + to) &&
            e.find(" -contains[") == std::string::npos) {
            const bool guess = e.find("_candidate[") != std::string::npos ||
                               e.find("[heuristic]") != std::string::npos;
            found = guess ? "candidate" : "certain";
        }
    }
    return found;
}

struct Callback {
    std::string what;
    std::string text; // of use.ts, behind its imports
    std::string expected;
    std::string to;

    friend void PrintTo(const Callback& c, std::ostream* out) { *out << c.what; }
};

/// `body` in a function: whether its call of `text` is that of a `Ctx`.
Callback given(std::string what, const std::string& body, std::string expected = "certain",
               std::string to = "ctx.ts:Ctx.text") {
    return {.what = std::move(what),
            .text = "export function run(app: App, ctx: Ctx) { " + body + " }\n",
            .expected = std::move(expected),
            .to = std::move(to)};
}

/// The same of what stands outside of any function.
Callback written(std::string what, std::string text, std::string to = "ctx.ts:Ctx.text") {
    return {.what = std::move(what),
            .text = std::move(text),
            .expected = "certain",
            .to = std::move(to)};
}

class Callbacks : public ::testing::TestWithParam<Callback> {};

TEST_P(Callbacks, TakeWhatTheyAreCalledWith) {
    const auto& c = GetParam();
    const Files files{
        {"ctx.ts", kCtx},
        {"types.ts", kTypes},
        {"app.ts", kApp},
        {"use.ts",
         "import { App, bound, boot, each, guard, mix, serve, stream, wrap } from './app';\n"
         "import type { Ctx, Other } from './ctx';\n"
         "import type { Another, H, Handler, Middleware, Tool } from './types';\n" +
             c.text}};
    EXPECT_EQ(used(files, c.to), c.expected) << c.what << "\n" << test::edges_of(files);
}

INSTANTIATE_TEST_SUITE_P(
    GivenToAFunction, Callbacks,
    ::testing::Values(
        given("the second argument", "stream(ctx, async (s) => { await s.text('x'); });"),
        given("one of a tuple's rest", "guard('x', (c) => c.text('x'));"),
        given("another of them", "guard('x', () => '', (c) => c.text('x'));"),
        given("the second parameter of the third", "stream(ctx, null!, (e, s) => s.text('x'));"),
        given("to a constant", "serve((c) => c.text('x'));"),
        given("without parentheses", "serve(c => c.text('x'));"),
        given("a function expression", "serve(function (c) { c.text('x'); });"),
        given("in parentheses", "serve(((c) => c.text('x')));"),
        given("what it takes has members", "serve((c) => c.req.param('x'));", "certain",
              "ctx.ts:Req.param"),
        given("taken apart", "serve(({ req }) => req.param('x'));", "certain", "ctx.ts:Req.param"),
        given("one inside another", "serve((c) => stream(c, async (s) => { s.text('x'); }));"),
        written("to a function of its own file", "function own(cb: (c: Ctx) => void) {}\n"
                                                 "own((c) => c.text('x'));\n"),
        given("to a constructor", "new App((c) => c.text('x'));"),
        given("a type with another name", "wrap((c) => c.text('x'));")));

INSTANTIATE_TEST_SUITE_P(
    GivenToAMethod, Callbacks,
    ::testing::Values(given("a method", "app.on('x', (c) => c.text('x'));"),
                      given("an alias of an alias", "app.use((c) => c.text('x'));"),
                      given("one named as a list's", "app.map((c) => c.text('x'));"),
                      given("the first of several signatures", "app.get((c) => c.text('x'));"),
                      given("behind a path", "app.get('/', (c) => c.text('x'));"),
                      given("the third", "app.get('/', null!, (c) => c.text('x'));"),
                      given("the ninth",
                            "app.get('/', null!, null!, null!, null!, null!, null!, null!, "
                            "(c) => c.text('x'));"),
                      given("of an event", "app.changed((c) => c.text('x'));"),
                      given("of an event with a list", "app.many((all) => all[0].text('x'));"),
                      given("of what a getter gives", "app.gone((c) => c.text('x'));"),
                      given("overloads that say one thing", "app.pick('x', (c) => c.text('x'));"),
                      given("the overload for a text", "app.tell('x', (c) => c.text('x'));"),
                      given("the one for a number", "app.tell(1, (c) => c.text('x'));", "certain",
                            "ctx.ts:Other.text")));

INSTANTIATE_TEST_SUITE_P(
    WrittenForAType, Callbacks,
    ::testing::Values(
        written("a variable", "export const h: Handler = (c) => c.text('x');\n"),
        written("a type of two", "export const h: H = (c) => c.text('x');\n"),
        written("of another type", "export const h: Another = (c) => c.text('x');\n",
                "ctx.ts:Other.text"),
        written("satisfies", "export const h = ((c) => c.text('x')) satisfies Handler;\n"),
        written(
            "returned",
            "export const make = (): Middleware => { return async (c) => { c.text('x'); } };\n"),
        written("the whole body", "export const make = (): Handler => (c) => c.text('x');\n"),
        written("a default", "export function f(h: Handler = (c) => c.text('x')) {}\n"),
        written("one of a list", "export const all: Handler[] = [(c) => c.text('x')];\n"),
        written("a field of a type with a name",
                "export const t: Tool = { run: (c) => c.text('x') };\n"),
        written("a field that may be missing",
                "boot({ run: null!, stop: (c) => { c.text('x'); } });\n"),
        written("a type of the same file", "type Own = (c: Ctx) => void;\n"
                                           "export const h: Own = (c) => { c.text('x'); };\n"),
        given("a member that is assigned", "app.failed = (c) => { c.text('x'); };"),
        given("one whose type has a name", "app.missed = (c) => c.text('x');")));

/// `assigned` to a method of a class in the same file.
Callback instead(std::string what, const std::string& assigned,
                 std::string to = "ctx.ts:Ctx.text") {
    return written(std::move(what),
                   "export function early(x: Desk) { x.plain = (c) => { c.text('a'); }; }\n"
                   "class Own { text(x: string) {} }\n"
                   "class Desk {\n  plain(c: Ctx): void {}\n"
                   "  second(name: string, c: Ctx) { return c; }\n  own(c: Own): void {}\n}\n"
                   "class Low extends Desk {}\n"
                   "export function run(x: Desk, low: Low) { " +
                       assigned + " }\n",
                   std::move(to));
}

INSTANTIATE_TEST_SUITE_P(
    InPlaceOfAMethod, Callbacks,
    ::testing::Values(
        instead("the first parameter", "x.plain = (c) => { c.text('x'); };"),
        instead("the second", "x.second = (name, c) => { c.text('x'); return c; };"),
        instead("of a type of the file", "x.own = (c) => { c.text('x'); };", "use.ts:Own.text"),
        instead("a method of the class above", "low.plain = (c) => { c.text('x'); };")));

INSTANTIATE_TEST_SUITE_P(
    NothingIsSaid, Callbacks,
    ::testing::Values(
        given("the wrong parameter", "stream(ctx, async (s, t) => { t.text('x'); });", "candidate"),
        given("the wrong argument", "stream((c) => c.text('x'));", "candidate"),
        given("more than it takes", "serve(null!, (c) => c.text('x'));", "candidate"),
        given("signatures that say two things", "app.torn('b', (c) => c.text('x'));", "candidate"),
        given("overloads that do", "app.tell(other(), (c) => c.text('x'));", "candidate"),
        given("a type that may be another", "app.either((c) => c.text('x'));", "candidate"),
        given("what the call decides", "each([ctx], (x) => x.text('x'));", "candidate"),
        given("what it decides within a bound", "bound(ctx, (x) => x.text('x'));", "candidate"),
        given("one that a tuple's last may be", "mix(() => {}, (c) => c.text('x'), () => '');",
              "candidate"),
        given("an event of no type", "app.raw((c) => c.text('x'));", "candidate"),
        given("behind a spread", "stream(...[], (s) => s.text('x'));", "candidate"),
        given("all of them, a list", "serve((...all) => all.text('x'));", "candidate"),
        given("a parameter of the name", "const go = (serve: any) => serve((c) => c.text('x'));",
              "candidate"),
        given("a type of its own", "serve((c: Other) => c.text('x'));", "none"),
        given("a type of the name in a function",
              "class Ctx { text(s: string) {} }\n  serve((c) => c.text('x'));")));

// A type that leads to itself, and one of ten to the sixth ways: an answer, and soon.
TEST(CallbacksOf, TypesInARingEnd) {
    std::string types = "import type { Ctx } from './ctx';\nexport type A = B | C;\n"
                        "export type B = A | C;\nexport type C = A | B;\n";
    for (int i = 0; i < 12; ++i) {
        types += "export type W" + std::to_string(i) + " =";
        for (int k = 0; k < 8; ++k) {
            types += " | W" + std::to_string(i + 1) + "<" +
                     std::string(1, static_cast<char>('a' + k)) + ">";
        }
        types += ";\n";
    }
    types += "export type W12<T> = (c: Ctx) => void;\n";
    for (const std::string type : {"A", "W0"}) {
        const Files files{{"ctx.ts", kCtx},
                          {"types.ts", types},
                          {"use.ts", "import type { " + type + " } from './types';\n" +
                                         "export const a: " + type + " = (c) => c.text('x');\n"}};
        EXPECT_EQ(used(files, "ctx.ts:Ctx.text"), "candidate") << type;
    }
}

// Two parts of an interface, each of which calls it with the `Ctx` of a library of its own: no
// type of a library has a member here, whichever of them it is.
TEST(CallbacksOf, TwoLibrariesNoneIsOfTheClassOfThatName) {
    const auto part = [](const std::string& library) {
        return "import type { Ctx } from '" + library +
               "';\nexport {};\ndeclare global { interface Shop { on(cb: (c: Ctx) => void): void } "
               "}\n";
    };
    for (const std::string other : {"one", "two"}) {
        const Files files{{"ctx.ts", kCtx},
                          {"a.ts", part("one")},
                          {"b.ts", part(other)},
                          {"use.ts", "export function run(shop: Shop) {\n"
                                     "  shop.on((c) => c.text('x'));\n}\n"}};
        EXPECT_NE(used(files, "ctx.ts:Ctx.text"), "certain") << other;
        EXPECT_NE(used(files, "ctx.ts:Other.text"), "certain") << other;
    }
}

// What the parameter is, other files say: a save of any of them is one of this answer.
class CallbackSaves : public ::testing::TestWithParam<Save> {};

TEST_P(CallbackSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(CallbackSaves, LeaveWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

const std::string kUse = "import { App, serve } from './app';\n"
                         "export function run(app: App) { ";

Save save(std::string name, const std::string& body, const std::string& path,
          const std::string& was, const std::string& now) {
    test::Project files{
        {"ctx.ts", kCtx}, {"types.ts", kTypes}, {"app.ts", kApp}, {"use.ts", kUse + body + " }\n"}};
    auto text = files.at(path);
    const auto at = text.find(was);
    EXPECT_NE(at, std::string::npos) << name << ": " << was;
    text.replace(at, was.size(), now);
    return {.name = std::move(name), .before = std::move(files), .written = {{path, text}}};
}

INSTANTIATE_TEST_SUITE_P(
    OfAnotherFile, CallbackSaves,
    ::testing::Values(
        save("TheFunctionCallsItWithAnother", "serve((c) => c.text('x'));", "app.ts",
             "serve = (cb: (c: Ctx)", "serve = (cb: (c: Other)"),
        save("TheMethodCallsItWithAnother", "app.on('x', (c) => c.text('x'));", "app.ts",
             "done: (c: Ctx)", "done: (c: Other)"),
        save("TheMethodTakesItInAnotherPlace", "app.on('x', (c) => c.text('x'));", "app.ts",
             "on(name: string, done", "on(name: string, more: number, done"),
        save("TheAliasSaysAnother", "app.use((c) => c.text('x'));", "types.ts",
             "Middleware = (c: Ctx", "Middleware = (c: Other"),
        save("TheAliasNamesAnother", "app.use((c) => c.text('x'));", "types.ts",
             "Same = Middleware", "Same = Another"),
        save("OneOfTheTypesSaysAnother", "app.get('/', (c) => c.text('x'));", "types.ts",
             "Middleware = (c: Ctx", "Middleware = (c: Other"),
        save("AnotherSignatureComes", "app.get('/', (c) => c.text('x'));", "types.ts",
             "  (handler: H<E>): void;\n", "  (path: number, h: Another): void;\n"),
        save("TheFieldHasAnotherType", "app.get('/', (c) => c.text('x'));", "app.ts",
             "get!: Routes<any>", "get!: Torn"),
        save("TheEventIsOfAnother", "app.changed((c) => c.text('x'));", "app.ts",
             "changed: Listen<Ctx>", "changed: Listen<Other>"),
        save("TheListenerTakesSomethingElse", "app.changed((c) => c.text('x'));", "types.ts",
             "listener: (e: T) =>", "listener: (e: Other) =>"),
        save("TheNameIsImportedFromElsewhere", "app.use((c) => c.text('x'));", "types.ts",
             "import type { Ctx, Other } from './ctx'",
             "import type { Other as Ctx, Ctx as Other } from './ctx'"),
        save("TheFileOfTheTypesGoes", "app.use((c) => c.text('x'));", "types.ts", kTypes, "")),
    [](const auto& save) { return save.param.name; });

} // namespace
