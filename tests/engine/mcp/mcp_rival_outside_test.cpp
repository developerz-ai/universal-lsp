// A type of the workspace and one of the same name of a library, which nobody has read: what a
// value of that has may be called like a member of ours, and is none.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"OutsideTypeScript",
         {{"a.ts", "export class Till { <!undock!>() {} }\n"},
          {"use.ts", R"(import * as Lib from 'lib';
import { Till } from './a';
export function both(t: Till, x: Lib.Till) {
  t.<<undock>>();
  x.<~undock~>();
}
)"},
          {"named.ts", R"(import { Till } from 'lib';
export function other(t: Till) {
  t.<~undock~>();
}
)"},
          {"own.ts", R"(import { Base } from 'lib';
interface Till extends Base { other: number }
export function other(t: Till) {
  t.<~undock~>();
}
)"}}},
        {"OutsidePython",
         {{"a.py", R"(class Till:
    def <!undock!>(self):
        pass
)"},
          {"use.py", R"(import a
import lib


def both(t: a.Till, x: lib.Till):
    t.<<undock>>()
    x.<~undock~>()
)"},
          {"named.py", R"(from lib import Till


def other(t: Till):
    t.<~undock~>()
)"},
          {"own.py", R"(from lib import Base


class Till(Base):
    pass
)"}}},
        {"OutsideJava",
         {{"a/Till.java", R"(package a;
public class Till {
  public void <!undock!>() {}
}
)"},
          {"u/Use.java", R"(package u;
import a.Till;
class Use {
  void both(Till t, lib.Till x) {
    t.<<undock>>();
    x.<~undock~>();
  }
}
)"},
          {"b/Till.java", R"(package b;
public class Till extends lib.Base {
}
)"}}},
        {"OutsideGo",
         {{"go.mod", R"(module shop

go 1.21
)"},
          {"a/a.go", R"(package a

type Till struct{}

func (t Till) <!Undock!>() {}
)"},
          {"main.go", R"(package main

import (
	"example.com/lib"
	"shop/a"
)

func both(t a.Till, x lib.Till) {
	t.<<Undock>>()
	x.<~Undock~>()
}
)"}}},
        {"OutsideUnnamed",
         {{"mirror.ts", R"(type Mirror = {
  signal: { <!aborted!>: boolean; reason?: unknown };
};
)"},
          {"types.ts", "export type Maybe<T> = T | null | undefined;\n"},
          {"use.ts", R"(import type { Maybe } from './types';
export const check = (signal: Maybe<AbortSignal>) => {
  return signal?.<~aborted~>;
};
)"}}},
        {"OutsideTypeScriptGlobal",
         {{"a.ts", "export interface Request { <!undock!>(): void }\n"},
          {"use.ts", R"(export function other(t: Request) {
  t.<~undock~>();
}
)"},
          {"ours.ts", R"(import { Request } from './a';
export function ours(t: Request) {
  t.<<undock>>();
}
)"}}},
        {"OutsideJavaStar",
         {{"a/Till.java", R"(package a;
public class Till {
  public void <!undock!>() {}
}
)"},
          {"u/Use.java", R"(package u;
import lib.*;
class Use {
  void other(Till t) {
    t.<~undock~>();
  }
}
)"}}},
        {"OutsideTypeScriptAmbient",
         {{"types.d.ts", "interface Till { <!undock!>(): void }\n"},
          {"use.ts", R"(export function both(t: Till, o: any) {
  t.<<undock>>();
  o.<~undock~>();
}
)"}}},
        // A name that is a word of the language elsewhere.
        {"WordOfTheLanguageKotlin", {{"a.kt", R"(package a
class Till { fun <!value!>() = 1 }
fun f(p: lib.Pier) = p.crane.<~value~>()
)"}}},
        {"WordOfTheLanguageCSharp",
         {{"a.cs", R"(public class Till { public int <!from!>() { return 1; } }
class Use { int F(Lib.Pier p) { return p.Crane.<~from~>(); } }
)"}}},
        {"WordOfTheLanguageSwift",
         {{"a.swift", R"(class Till { func <!lazy!>() -> Int { return 1 } }
func f(p: Pier) -> Int { return p.crane.<~lazy~>() }
)"}}},
    };
    return kCases;
}

class EngineMcpRivalOutside : public MarkedRenames {};

TEST_P(EngineMcpRivalOutside, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpRivalOutside, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

} // namespace
} // namespace ulsp::test
