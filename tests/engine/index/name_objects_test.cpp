// A method of an object that no type names: `{ tick() {} }`, `new Source() { ... }`. It may be
// what the subject asks for, so an answer about the subject tells of it, unless the object is
// proven to be of another type. The same for a value whose type is worked out of another.
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <ostream>

namespace {

using namespace ulsp;
using test::Files;

struct ObjectCase {
    const char* name;
    Files files;
    std::string of;
    std::set<std::string> told;  // each is in the answer
    std::set<std::string> other; // none is
};

void PrintTo(const ObjectCase& c, std::ostream* out) {
    *out << c.name;
}

class NameObjects : public test::NameUses, public testing::WithParamInterface<ObjectCase> {};

TEST_P(NameObjects, AreTold) {
    const auto& c = GetParam();
    load(c.files);
    const auto told = this->told(c.of);
    for (const auto& place : c.told) {
        EXPECT_TRUE(told.contains(place)) << place << " of " << c.of;
    }
    for (const auto& place : c.other) {
        EXPECT_FALSE(told.contains(place)) << place << " is no " << c.of;
    }
}

const std::pair<std::string, std::string> kPort{
    "src/port.ts", "export interface Clock { tick(n: number): number; zone: string }\n"
                   "export interface Drum { tick(n: number): number }\n"
                   "export class Watch { tick(n: number) { return n; } }\n"
                   "export function run(c: Clock) { return c.tick(1); }\n"
                   "export function each(cs: Clock[]) { return cs.length; }\n"
                   "export type Deps = { clock: Clock; on: { tick(n: number): number } };\n"
                   "export function boot(name: string, deps: Deps) { return name; }\n"};

Files with(const std::string& use) {
    return {kPort,
            {"src/use.ts", "import * as port from './port';\n"
                           "import type { Clock, Deps, Drum } from './port';\n" +
                               use}};
}

INSTANTIATE_TEST_SUITE_P(
    TypeScript, NameObjects,
    testing::Values(
        ObjectCase{
            "Returned",
            with("export function make(): Clock { return { tick(n) { return n }, zone: '' } }\n"
                 "export const fake = (): Clock => ({ tick: (n) => n, zone: '' });\n"),
            "Clock.tick",
            {"src/use.ts:3", "src/use.ts:4"},
            {}},
        ObjectCase{"Annotated",
                   with("const a: Clock = { tick: (n) => n, zone: '' };\n"
                        "const b = { tick: (n: number) => n, zone: '' } satisfies Clock;\n"
                        "const c = { tick: (n: number) => n } as Clock;\n"),
                   "Clock.tick",
                   {"src/use.ts:3", "src/use.ts:4", "src/use.ts:5"},
                   {}},
        ObjectCase{
            "Given",
            with("port.run({ tick: (n) => n, zone: '' });\n"
                 "port.boot('', { clock: { tick: (n) => n, zone: '' }, on: { tick: (n) => n } });\n"
                 "port.each([{ tick: (n) => n, zone: '' }]);\n"),
            "Clock.tick",
            {"src/use.ts:3", "src/use.ts:4", "src/use.ts:5"},
            {}},
        ObjectCase{"GivenLater",
                   with("const c = { tick: (n: number) => n, zone: '' };\nport.run(c);\n"),
                   "Clock.tick",
                   {"src/use.ts:3"},
                   {}},
        ObjectCase{"AskedOfTheObject",
                   {kPort,
                    {"src/use.ts", "import { run } from './port';\n"
                                   "export function go() {\n  const c = { beat() {}, tick: (n: "
                                   "number) => n, zone: '' };\n"
                                   "  return run(c);\n}\n"}},
                   "src/use.ts:tick",
                   {"src/port.ts:1"},
                   {}},
        ObjectCase{"OfAnotherType",
                   with("const d: Drum = { tick: (n) => n };\n"),
                   "Clock.tick",
                   {},
                   {"src/use.ts:3", "src/port.ts:3"}},
        ObjectCase{"OfATypeFromOutside",
                   {kPort,
                    {"src/use.ts", "import type { Handler } from 'elsewhere';\n"
                                   "const h: Handler = { tick: (n) => n };\n"}},
                   "Watch.tick",
                   {},
                   {"src/use.ts:2"}},
        // `this.tick = ...` was a definition of nobody's, and a rename said nothing of it.
        ObjectCase{
            "GivenToAnObjectOfTheClass",
            with("export class Own implements Clock {\n  zone = '';\n"
                 "  tick(n: number) {\n    this.tick = (m) => m + n;\n    return n;\n  }\n}\n"
                 "export class Late implements Clock {\n  zone = '';\n"
                 "  tick!: Clock['tick'];\n"
                 "  constructor() {\n    this.tick = (n) => n;\n  }\n}\n"
                 "export class Bell {\n  tick() {\n    this.tick = () => 1;\n  }\n}\n"),
            "Clock.tick",
            {"src/use.ts:6", "src/use.ts:14"},
            {"src/use.ts:19"}},
        ObjectCase{"OfTheClassThatIsGivenAnother",
                   with("export class Bell {\n  tick() {\n    this.tick = () => 1;\n  }\n}\n"),
                   "Bell.tick",
                   {"src/use.ts:5"},
                   {}},
        ObjectCase{"AddedToInAnotherFile",
                   {{"src/ctx.ts", "export interface Render { (text: string): string }\n"},
                    {"src/index.ts", "export type { Render } from './ctx';\n"},
                    {"src/near.ts", "import './ctx';\ndeclare module './ctx' {\n"
                                    "  interface Render { (text: number): string }\n}\n"},
                    {"src/deep/far.ts", "import '../index';\ndeclare module '../index' {\n"
                                        "  interface Render { (text: boolean): string }\n}\n"},
                    {"lib/ctx.ts", "export interface Render { (): string }\n"},
                    {"lib/near.ts", "import './ctx';\ndeclare module './ctx' {\n"
                                    "  interface Render { (text: number): string }\n}\n"}},
                   "src/ctx.ts:Render",
                   {"src/near.ts:3", "src/deep/far.ts:3"},
                   {"lib/ctx.ts:1", "lib/near.ts:3"}},
        ObjectCase{"ThatAddsToOneOfAnotherFile",
                   {{"src/ctx.ts", "export interface Render { (text: string): string }\n"},
                    {"src/near.ts", "import './ctx';\ndeclare module './ctx' {\n"
                                    "  interface Render { (text: number): string }\n}\n"}},
                   "src/near.ts:Render",
                   {"src/ctx.ts:1"},
                   {}},
        ObjectCase{"WorkedOutOfAFunction",
                   {{"src/hub.ts", "export interface Hub { start(): void }\n"
                                   "export function createHub(): Hub { return null as never }\n"},
                    {"src/use.ts",
                     "import type { createHub } from './hub';\n"
                     "let hub: ReturnType<typeof createHub> | undefined;\n"
                     "export function a() { hub?.start(); }\n"
                     "export function b(d: { h: ReturnType<typeof createHub> }) { d.h.start(); }\n"
                     "type Props = Hub;\n"
                     "export function c(p: Partial<Props>) { p.start(); }\n"}},
                   "Hub.start",
                   {"src/use.ts:3", "src/use.ts:4", "src/use.ts:6"},
                   {}}),
    [](const auto& each) { return std::string(each.param.name); });

INSTANTIATE_TEST_SUITE_P(
    OtherLanguages, NameObjects,
    testing::Values(
        ObjectCase{"JavaAnonymousClass",
                   {{"src/shop/Source.java",
                     "package shop;\npublic interface Source {\n  int next(int n);\n}\n"},
                    {"src/shop/Use.java",
                     "package shop;\nclass Use {\n  Source make() {\n    return new Source() {\n"
                     "      public int next(int n) { return n; }\n    };\n  }\n}\n"}},
                   "Source.next",
                   {"src/shop/Use.java:5"},
                   {}},
        ObjectCase{
            "KotlinObjectExpression",
            {{"src/Source.kt", "package shop\ninterface Source {\n  fun next(n: Int): Int\n}\n"},
             {"src/Use.kt", "package shop\nfun make(): Source = object : Source {\n"
                            "  override fun next(n: Int) = n\n}\n"}},
            "Source.next",
            {"src/Use.kt:3"},
            {}},
        ObjectCase{"PhpAnonymousClass",
                   {{"src/Source.php",
                     "<?php\ninterface Source {\n  public function next(int $n): int;\n}\n"},
                    {"src/use.php",
                     "<?php\nfunction make(): Source {\n  return new class implements Source {\n"
                     "    public function next(int $n): int { return $n; }\n  };\n}\n"}},
                   "Source::next",
                   {"src/use.php:4"},
                   {}}),
    [](const auto& each) { return std::string(each.param.name); });

} // namespace
