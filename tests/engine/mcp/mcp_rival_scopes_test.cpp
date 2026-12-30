// A name that something nearer has, and not for this place: what is given to an object, what a
// block or a callback has for itself, the other side of a class, what a trait or a module of the
// same name declares.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"GivenToAnObjectTypeScript",
         {{"a.ts", "export function <!undock!>(): number { return 1; }\n"},
          {"use.ts", R"(import { <<undock>> } from './a';
declare const window: any;
const kit: any = {};
kit.undock = () => 5;
window.undock = () => 5;
export function go(): number {
  return <<undock>>() + kit.undock();
}
export function inside(): number {
  kit.undock = () => 6;
  return <<undock>>();
}
)"}}},
        {"GivenBesideItTypeScript", {{"a.ts", R"(export function <!undock!>(): number { return 1; }
const kit: any = {};
kit.undock = () => 5;
(kit as any).undock = () => 6;
export function go(): number {
  return <<undock>>() + kit.undock();
}
)"}}},
        {"TheObjectsTypeScript", {{"a.ts", R"(const kit: any = {};
kit.<!undock!> = () => 5;
export function undock(): number { return 1; }
export function go(): number {
  return undock();
}
export function all(): number {
  return kit.<~undock~>();
}
)"}}},
        {"GivenInAFunctionTypeScript",
         {{"a.ts", R"(export const kit: any = {};
export function setup() {
  kit.<!undock!> = () => 5;
}
export const v = kit.<~undock~>();
)"},
          {"use.ts", R"(import { kit } from './a';
export const v = kit.<~undock~>();
)"}}},
        {"GivenToAPrototypeJavaScript", {{"a.js", R"(function <!undock!>() { return 1; }
class Till {}
Till.prototype.undock = function () { return 2; };
exports.go = () => <<undock>>();
)"}}},
        {"GivenToTheModuleJavaScript",
         {{"kit.js", R"(function undock() { return 1; }
module.exports = { undock };
)"},
          {"main.js", R"(const { undock } = require('./kit');
exports.<!undock!> = () => undock() + 1;
)"},
          {"use.js", R"(const { <<undock>> } = require('./main');
exports.go = () => <<undock>>();
)"}}},
        {"AVariablesTooJavaScript", {{"a.js", R"(const kit = {};
const <<undock>> = kit.<!undock!> = function (n) { return n; };
exports.go = () => <<undock>>(1);
exports.all = () => kit.<<undock>>(1);
exports.other = (x) => x.<~undock~>(1);
)"}}},
        {"MadeInACallbackTypeScript", {{"a.ts", R"(suite('one', () => {
  class Base { <!undock!>() {} }
  class Till extends Base { static <~undock~>() {} }
  test('made', () => {
    new Till().<<undock>>();
  });
  test('named', () => {
    Till.undock();
  });
});
)"}}},
        {"MadeByItsModuleJavaScript",
         {{"a.js", R"(class Till {
  <!undock!>() { return 1; }
  static undock() { return 'x'; }
}
export default new Till();
)"},
          {"face.js", "export { default as till } from './a';\n"},
          {"use.js", R"(import Till from './a';
import { till } from './face';
export const go = () => Till.<<undock>>() + till.<<undock>>();
)"}}},
        // A guess, but `Till` is the class for certain, and no other `undock` could be meant.
        {"OfAnInstanceAloneJavaScript",
         {{"a.js", R"(export class Till {
  <!undock!>() { return 1; }
}
)"},
          {"use.js", R"(import { Till } from './a';
export const go = () => Till.<<undock>>();
export const all = () => new Till().<<undock>>();
)"}}},
        {"NamedInItselfJavaScript",
         {{"a.js", "export function <!undock!>() { return 1; }\n"},
          {"use.js", R"(import { <<undock>> } from './a';
const kit = {};
kit.undock = function undock(n) {
  return n ? undock(n - 1) : 0;
};
export const go = () => <<undock>>();
)"}}},
        {"ACallbacksTypeScript",
         {{"a.ts", "export function <!undock!>(): number { return 1; }\n"},
          {"use.ts", R"(import { <<undock>> } from './a';
setTimeout(function undock() { return 2; }, 1);
export const v = <<undock>>();
)"}}},
        {"ABlocksTypeScript",
         {{"a.ts", R"(export function <!undock!>(): number { return 1; }
export function go(n: number): number {
  if (n) { const undock = () => 7; undock(); }
  for (const undock = () => 7; n < 3; n++) { undock(); }
  switch (n) { case 1: const undock = () => 7; undock(); }
  return <<undock>>();
}
export class Till {
  static { const undock = () => 7; undock(); }
  size() { return <<undock>>(); }
}
)"},
          {"use.ts", R"(import { <<undock>> } from './a';
if (Math.random() > 2) { const undock = () => 7; undock(); }
export function go(n: number): number {
  if (n) { let undock = function () { return 7; }; undock(); }
  return <<undock>>();
}
)"}}},
        {"TheBlocksTypeScript", {{"a.ts", R"(export function undock(): number { return 1; }
export function go(n: number): number {
  if (n) {
    const <!undock!> = () => 7;
    <<undock>>();
  }
  return undock();
}
)"}}},
        {"ABlocksJavaScript", {{"a.js", R"(function <!undock!>() { return 1; }
function go(n) {
  if (n) { const undock = async () => 7; undock(); }
  return <<undock>>();
}
exports.go = go;
)"}}},
        {"TheTypesOwnRust", {{"src/lib.rs", R"(pub trait Door {
    fn <~undock~>(&self) -> u8 { 1 }
}
pub struct Till;
impl Till {
    pub fn <!undock!>(&self) -> u8 {
        <Self as Door>::undock(self)
    }
}
impl Door for Till {}
pub fn go(t: &Till) -> u8 {
    t.<<undock>>() + <Till as Door>::undock(t)
}
)"}}},
        {"TheTraitsRust", {{"src/lib.rs", R"(pub trait Door {
    fn <!undock!>(&self) -> u8 { 1 }
}
pub struct Till;
impl Till {
    pub fn <~undock~>(&self) -> u8 {
        <Self as Door>::<<undock>>(self)
    }
}
impl Door for Till {}
pub fn go(t: &Till) -> u8 {
    <Till as Door>::<<undock>>(t) + t.undock()
}
)"}}},
        {"ALibrarysTraitRust", {{"src/lib.rs", R"(pub struct Till;
impl Till {
    pub fn <!default!>() -> Till {
        <Self as Default>::<~default~>()
    }
}
impl Default for Till {
    fn default() -> Till {
        Till
    }
}
)"}}},
        {"AnInstancesTypeScript", {{"a.ts", R"(export class Till {
  <!undock!>(): number { return 1; }
}
export class Door extends Till {
  static <~undock~>(): string { return 'x'; }
  go(): number {
    return this.<<undock>>() + super.<<undock>>();
  }
  static all(): string {
    return this.undock() + Door.undock();
  }
}
export function go(d: Door): number {
  return d.<<undock>>() + new Door().<<undock>>();
}
)"}}},
        {"TheClasssTypeScript",
         {{"a.ts", R"(export class Till {
  static <!undock!>(): number { return 1; }
}
export class Door extends Till {
  <~undock~>(): string { return 'x'; }
  static go(): number {
    return this.<<undock>>() + super.<<undock>>();
  }
  go(): string {
    return this.undock();
  }
}
)"},
          {"use.ts", R"(import { Door } from './a';
export function go(d: Door): string {
  return d.undock();
}
export const all = Door.<<undock>>();
)"}}},
        {"AnInstancesJavaScript", {{"a.js", R"(class Till {
  <!undock!>() { return 1; }
}
class Door extends Till {
  static <~undock~>() { return 'x'; }
  go() {
    return this.<<undock>>();
  }
}
exports.go = () => new Door().<<undock>>();
exports.all = () => Door.undock();
)"}}},
        {"BehindAStarTypeScript",
         {{"a.ts", "export class <!Door!> { n = 1; }\n"},
          {"kit.ts", R"(export * from './a';
class Door { s = 'x'; }
export const v = new Door().s;
)"},
          {"use.ts", R"(import * as kit from './kit';
export function go(d: kit.<<Door>>): number { return d.n; }
export function all(d: kit.<<Door>>[], one?: kit.<<Door>> | null): number { return d.length; }
export let last: kit.<<Door>>;
export class Gate extends kit.<<Door>> {}
export const made = new kit.<<Door>>();
export const two: any = [kit.<<Door>>];
)"}}},
        {"BehindAListTypeScript",
         {{"a.ts", "export class <!Door!> { n = 1; }\n"},
          {"kit.ts", R"(export { <<Door>> } from './a';
class Door { s = 'x'; }
export const v = new Door().s;
)"},
          {"use.ts", R"(import * as kit from './kit';
export function go(d: kit.<<Door>>): number { return d.n; }
)"}}},
        {"OfAValueBehindAModuleTypeScript",
         {{"a.ts", R"(export const box = {
  <!undock!>(): number { return 1; },
};
)"},
          {"kit.ts", R"(export * from './a';
export function undock(): string { return 'x'; }
)"},
          {"use.ts", R"(import * as kit from './kit';
export const v = kit.box.<<undock>>();
export const w = kit.undock();
)"}}},
    };
    return kCases;
}

class EngineMcpRivalScopes : public MarkedRenames {};

TEST_P(EngineMcpRivalScopes, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpRivalScopes, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

} // namespace
} // namespace ulsp::test
