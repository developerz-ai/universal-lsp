// Two types of one name, each with a member of one name, in two files or in one: how they are
// called does not tell them apart, and what is proven of each place does.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"TwoFilesTypeScript",
         {{"a.ts", "export class Till { <!undock!>() {} }\n"},
          {"b.ts", "export class Till { undock() {} }\n"},
          {"use.ts", R"(import { Till } from './a';
import * as B from './b';
import { lib } from 'lib';
export function both(t: Till, b: B.Till) {
  t.<<undock>>();
  b.undock();
}
export function doubt(t: Till) {
  t.<<undock>>();
  lib().<~undock~>();
}
export function other(b: B.Till) {
  b.undock();
}
)"}}},
        {"TwoFilesTypeScriptFields",
         {{"a.ts", "export interface Stats { <!attempts!>: number }\n"},
          {"b.ts", R"(interface Stats { attempts: number }
export function test() {
  const stats = (globalThis as any).stats as Stats | undefined;
  const before = { ...stats };
  return stats.attempts -
    before.<~attempts~>;
}
)"}}},
        {"TwoFilesPython",
         {{"a.py", R"(class Till:
    def <!undock!>(self):
        pass
)"},
          {"b.py", R"(class Till:
    def undock(self):
        pass


def both(t: Till, o):
    t.undock()
    o.<~undock~>()
)"},
          {"use.py", R"(import a
import b
from lib import lib


def both(t: a.Till, u: b.Till):
    t.<<undock>>()
    u.undock()


def doubt(t: a.Till):
    t.<<undock>>()
    lib().<~undock~>()


def other(u: b.Till):
    u.undock()
)"}}},
        {"TwoFilesJava",
         {{"a/Till.java", R"(package a;
public class Till {
  public void <!undock!>() {}
}
)"},
          {"b/Till.java", R"(package b;
public class Till {
  public void undock() {}
}
)"},
          {"u/Use.java", R"(package u;
import a.Till;
class Use {
  void both(Till t, b.Till x) {
    t.<<undock>>();
    x.undock();
  }
  void doubt(Till t) {
    t.<<undock>>();
    lib.Lib.get().<~undock~>();
  }
  void other(b.Till x) {
    x.undock();
  }
}
)"}}},
        {"TwoFilesKotlin",
         {{"a/Till.kt", R"(package a

class Till { fun <!undock!>() {} }
)"},
          {"b/Till.kt", R"(package b

class Till { fun undock() {} }
)"},
          {"u/Use.kt", R"(package u

import a.Till

fun both(t: Till, x: b.Till) {
    t.<<undock>>()
    x.undock()
}

fun doubt(t: Till) {
    t.<<undock>>()
    lib.get().<~undock~>()
}

fun other(x: b.Till) {
    x.undock()
}
)"}}},
        {"TwoFilesCSharp",
         {{"A.cs", R"(namespace A;
public class Till { public void <!Undock!>() {} }
)"},
          {"B.cs", R"(namespace B;
public class Till { public void Undock() {} }
)"},
          {"Use.cs", R"(using A;
namespace App;
class Use {
  void Both(Till t, B.Till x) {
    t.<<Undock>>();
    x.Undock();
  }
  void Doubt(Till t) {
    t.<<Undock>>();
    Lib.Get().<~Undock~>();
  }
  void Other(B.Till x) {
    x.Undock();
  }
}
)"}}},
        {"TwoFilesGo",
         {{"go.mod", R"(module shop

go 1.21
)"},
          {"a/a.go", R"(package a

type Till struct{}

func (t Till) <!Undock!>() {}
)"},
          {"b/b.go", R"(package b

type Till struct{}

func (t Till) Undock() {}
)"},
          {"main.go", R"(package main

import (
	"example.com/lib"
	"shop/a"
	"shop/b"
)

func both(t a.Till, x b.Till) {
	t.<<Undock>>()
	x.Undock()
}

func doubt(t a.Till) {
	t.<<Undock>>()
	lib.Get().<~Undock~>()
}

func other(x b.Till) {
	x.Undock()
}
)"}}},
        {"TwoFilesRust",
         {{"Cargo.toml", R"([package]
name = "kit"
version = "0.1.0"
edition = "2021"
)"},
          {"src/a.rs", R"(pub struct Till;
impl Till {
    pub fn <!undock!>(&self) {}
}
)"},
          {"src/b.rs", R"(pub struct Till;
impl Till {
    pub fn undock(&self) {}
}
)"},
          {"src/lib.rs", R"(pub mod a;
pub mod b;

pub fn both(t: a::Till, x: b::Till) {
    t.<<undock>>();
    x.undock();
}

pub fn doubt(t: a::Till) {
    t.<<undock>>();
    ext::get().<~undock~>();
}

pub fn other(x: b::Till) {
    x.undock();
}
)"}}},
        {"TwoFilesPhp",
         {{"src/a.php", R"(<?php
namespace A;
class Till { public function <!undock!>() {} }
)"},
          {"src/b.php", R"(<?php
namespace B;
class Till { public function undock() {} }
)"},
          {"src/use.php", R"(<?php
namespace U;
use A\Till;
function both(Till $t, \B\Till $x) {
    $t-><<undock>>();
    $x->undock();
}
function doubt(Till $t, $y) {
    $t-><<undock>>();
    $y-><~undock~>();
}
function other(\B\Till $x) {
    $x->undock();
}
)"}}},
        {"TwoFilesSwift",
         {{"Package.swift", R"(// swift-tools-version:5.5
import PackageDescription
let package = Package(name: "K", targets: [.target(name: "A"), .target(name: "B"), .target(name: "U", dependencies: ["A", "B"])])
)"},
          {"Sources/A/a.swift", "public class Till { public func <!undock!>() {} }\n"},
          {"Sources/B/b.swift", "public class Till { public func undock() {} }\n"},
          {"Sources/U/u.swift", R"(import A
import B
func both(t: A.Till, x: B.Till) {
  t.<<undock>>()
  x.<~undock~>()
}
)"}}},
        {"NestedRuby",
         {{"a.rb", R"(module A
  class Till
    def <!undock!>
    end
  end
end
module B
  class Till
    def undock
    end
  end
end
)"},
          {"use.rb", R"(def both
  A::Till.new.<<undock>>
  B::Till.new.undock
end

def doubt(x)
  A::Till.new.<<undock>>
  x.<~undock~>
end

def other
  B::Till.new.undock
end
)"}}},
        {"NestedTypeScript", {{"a.ts", R"(export namespace A {
  export class Till { <!undock!>() {} }
}
export namespace B {
  export class Till { undock() {} }
}
export function both(t: A.Till, x: B.Till) {
  t.<<undock>>();
  x.undock();
}
export function doubt(t: A.Till, y: any) {
  t.<<undock>>();
  y.<~undock~>();
}
export function other(x: B.Till) {
  x.undock();
}
)"}}},
        {"NestedPython", {{"a.py", R"(class A:
    class Till:
        def <!undock!>(self):
            pass


class B:
    class Till:
        def undock(self):
            pass


def both(t: A.Till, u: B.Till):
    t.<<undock>>()
    u.undock()


def doubt(t: A.Till, y):
    t.<<undock>>()
    y.<~undock~>()


def other(u: B.Till):
    u.undock()
)"}}},
        {"NestedJava", {{"k/Kit.java", R"(package k;
public class Kit {
  static class A {
    static class Till { void <!undock!>() {} }
  }
  static class B {
    static class Till { void undock() {} }
  }
  void both(A.Till t, B.Till x) {
    t.<<undock>>();
    x.undock();
  }
  void doubt(A.Till t) {
    t.<<undock>>();
    lib.Lib.get().<~undock~>();
  }
  void other(B.Till x) {
    x.undock();
  }
}
)"}}},
        {"NestedCSharp",
         {{"A.cs", R"(namespace A { public class Till { public void <!Undock!>() {} } }
namespace B { public class Till { public void Undock() {} } }
class Use {
  void Both(A.Till t, B.Till x) {
    t.<<Undock>>();
    x.Undock();
  }
  void Other(B.Till x) {
    x.Undock();
  }
}
)"}}},
        {"NestedRust",
         {{"Cargo.toml", R"([package]
name = "kit"
version = "0.1.0"
edition = "2021"
)"},
          {"src/lib.rs", R"(pub mod a {
    pub struct Till;
    impl Till { pub fn <!undock!>(&self) {} }
}
pub mod b {
    pub struct Till;
    impl Till { pub fn undock(&self) {} }
}
pub fn both(t: a::Till, x: b::Till) {
    t.<<undock>>();
    x.undock();
}
pub fn other(x: b::Till) {
    x.undock();
}
)"}}},
        {"NestedCpp",
         {{"a.hpp", R"(#pragma once
namespace a { class Till { public: void <!undock!>(); }; }
namespace b { class Till { public: void undock(); }; }
)"},
          {"use.cpp", R"(#include "a.hpp"
void both(a::Till& t, b::Till& x) {
  t.<<undock>>();
  x.undock();
}
void other(b::Till& x) {
  x.undock();
}
)"}}},
        {"NameBehindAPathPhp",
         {{"src/A/Till.php", "<?php\nnamespace App\\A;\nclass Till {}\n"},
          {"src/B/Till.php", "<?php\nnamespace App\\B;\nclass <!Till!> {}\n"},
          {"src/Use.php", R"(<?php
namespace App;
use App\A\Till;
use App\B;
class Sub extends B\<<Till>> {}
class Two extends Till {}
function f() { return new B\<<Till>>(); }
function g() { return new Till(); }
function h() { return \App\B\<<Till>>::class; }
function i(B\<<Till>> $t, Till $u) { return $u; }
)"}}},
        {"NameBehindNonePhp",
         {{"src/A/Till.php", "<?php\nnamespace App\\A;\nclass <!Till!> {}\n"},
          {"src/B/Till.php", "<?php\nnamespace App\\B;\nclass Till {}\n"},
          {"src/Use.php", R"(<?php
namespace App;
use App\A\<<Till>>;
use App\B;
class Sub extends B\Till {}
class Two extends <<Till>> {}
function h() { return \App\B\Till::class; }
function i(B\Till $t, <<Till>> $u) { return $u; }
)"}}},
    };
    return kCases;
}

class EngineMcpRivalTypes : public MarkedRenames {};

TEST_P(EngineMcpRivalTypes, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpRivalTypes, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

} // namespace
} // namespace ulsp::test
