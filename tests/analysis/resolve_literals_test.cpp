// A method of an object literal overrides that of the type the literal is written for
// (types/expected.cpp, resolve/literal_types.hpp): the edge that a rename, `impact` and
// "who implements this" stand on. Only where the type is proven, by whichever file says it.
#include "override_edges.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using test::Files;

const std::string kPort =
    "export interface Clock { tick(n: number): number; readonly zone: string }\n"
    "export interface Loud extends Clock { ring(): void }\n"
    "export interface Drum { tick(n: number): number }\n"
    "export type Deps = { clock: Clock; clocks: Clock[] };\n"
    "export function run(c: Clock | undefined) { return c; }\n"
    "export const boot = (name: string, deps: Partial<Deps>) => name;\n"
    "export function all(...cs: Clock[]) { return cs; }\n"
    "export function each(cs: readonly Clock[]) { return cs; }\n"
    "export function of<T extends Clock>(c: T, n: T[]) { return c; }\n"
    "export function any<T>(c: T) { return c; }\n"
    "export class Hub {\n  constructor(readonly c: Clock) {}\n"
    "  start(this: Hub, c: Clock) { return c; }\n  static make(c: Clock) { return new Hub(c); "
    "}\n}\n";

/// `use` in a file that imports all of those.
test::OverrideCase use(std::string why, const std::string& text, std::string wanted) {
    return {std::move(why),
            {{"port.ts", kPort},
             {"use.ts", "import * as port from './port';\n"
                        "import { run, boot, all, each, of, any, Hub } from './port';\n"
                        "import type { Clock, Deps, Drum, Loud } from './port';\n" +
                            text}},
            std::move(wanted)};
}

TEST(LiteralOverrides, WhereTheTypeIsWrittenBesideIt) {
    test::expect_overrides({
        use("returned", "export function make(): Clock { return { tick(n) { return n } } }\n",
            "make.tick>Clock.tick"),
        use("the whole body", "export const make = (): Clock => ({ tick: (n) => n });\n",
            "make.tick>Clock.tick"),
        use("a promise of it",
            "export async function make(): Promise<Clock> { return { tick: (n) => n } }\n",
            "make.tick>Clock.tick"),
        use("a variable", "export const c: Clock = { tick: (n) => n };\n", "c.tick>Clock.tick"),
        use("one that may be null", "let c: Clock | null = { tick: (n) => n };\n",
            "c.tick>Clock.tick"),
        use("satisfies", "export const c = { tick: (n: number) => n } satisfies Clock;\n",
            "c.tick>Clock.tick"),
        use("as", "export const c = { tick: (n: number) => n } as Clock;\n", "c.tick>Clock.tick"),
        use("a field", "export class Own { c: Clock = { tick: (n) => n } }\n",
            "Own.c.tick>Clock.tick"),
        use("a default", "export function f(c: Clock = { tick: (n) => n }) {}\n",
            "f.tick>Clock.tick"),
        use("part of it", "export const c: Partial<Clock> = { tick: (n) => n };\n",
            "c.tick>Clock.tick"),
        use("inherited", "export const c: Loud = { tick: (n) => n, ring() {} };\n",
            "c.ring>Loud.ring c.tick>Clock.tick"),
        use("of a module", "export const c: port.Clock = { tick: (n) => n };\n",
            "c.tick>Clock.tick"),
        use("a member of it", "export const d: Deps = { clock: { tick: (n) => n }, clocks: [] };\n",
            "d.tick>Clock.tick"),
        use("an element", "export const cs: Clock[] = [{ tick: (n) => n }];\n",
            "cs.tick>Clock.tick"),
    });
}

TEST(LiteralOverrides, WhereAFunctionTakesIt) {
    test::expect_overrides({
        use("its parameter", "run({ tick: (n) => n });\n", "tick>Clock.tick"),
        use("through the module", "port.run({ tick: (n) => n });\n", "tick>Clock.tick"),
        use("a member of the second", "boot('', { clock: { tick: (n) => n } });\n",
            "tick>Clock.tick"),
        use("one of the rest", "all(run(), { tick: (n) => n });\n", "tick>Clock.tick"),
        use("one of a list", "each([{ tick: (n) => n }]);\n", "tick>Clock.tick"),
        use("a bound parameter", "of({ tick: (n) => n }, []);\n", "tick>Clock.tick"),
        use("a constructor", "new Hub({ tick: (n) => n });\n", "tick>Clock.tick"),
        use("a method", "export function f(h: Hub) { h.start({ tick: (n) => n }); }\n",
            "f.tick>Clock.tick"),
        use("a method of the class", "Hub.make({ tick: (n) => n });\n", "tick>Clock.tick"),
        {"one of its own file",
         {{"a.ts", "interface Clock { tick(): void }\nfunction run(c: Clock) {}\n"
                   "run({ tick() {} });\n"}},
         "tick>Clock.tick"},
    });
}

TEST(LiteralOverrides, NothingIsSaidWhereNothingIsProven) {
    test::expect_overrides({
        use("no type", "export const c = { tick: (n: number) => n };\n", ""),
        use("a free parameter", "any({ tick: (n: number) => n });\n", ""),
        use("behind a spread", "boot(...['', {}], { clock: { tick: (n) => n } });\n", ""),
        use("another parameter", "boot({ tick: (n) => n } as never, {});\n", ""),
        use("the variable of that name",
            "export function f(run: (x: unknown) => void) { run({ tick: (n: number) => n }); }\n",
            ""),
        use("another type", "export const d: Drum = { tick: (n) => n };\n", "d.tick>Drum.tick"),
        use("a type of its own",
            "export function f() {\n  interface Clock { tock(): void }\n"
            "  const c: Clock = { tick: () => 1 } as Clock;\n  return c;\n}\n",
            ""),
    });
}

// The parameter's type is another file's to say, so a save of that file is one of this answer.
TEST(LiteralOverrides, ASaveOfTheFunctionChangesThem) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    const Files files{{"port.ts", kPort},
                      {"take.ts", "import type { Drum } from './port';\n"
                                  "export function take(d: Drum) {}\n"},
                      {"use.ts", "import { take } from './take';\ntake({ tick: (n) => n });\n"}};
    test::load(g, files);
    EXPECT_EQ(test::overrides(test::reference_edges(g)), "tick>Drum.tick");
    test::feed(g, "take.ts",
               "import type { Clock } from './port';\nexport function take(d: Clock) {}\n");
    g.settle();
    EXPECT_EQ(test::overrides(test::reference_edges(g)), "tick>Clock.tick");
}

} // namespace
