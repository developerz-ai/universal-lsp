// Two definitions of one name in one type, or one of them in none: overloads, a static method
// beside an instance's, a field beside a method, a pair of accessors, a function beside a method.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"OverloadsJava",
         {{"a/Till.java", R"(package a;
public class Till {
  public void <!undock!>() {}
  public void undock(int n) {}
  void both() {
    this.<<undock>>();
    this.undock(1);
  }
  void other() {
    undock(1);
  }
}
)"},
          {"a/Use.java", R"(package a;
class Use {
  void both(Till t) {
    t.<<undock>>();
    t.undock(1);
  }
  void other(Till t) {
    t.undock(1);
  }
}
)"}}},
        {"OverloadsKotlin", {{"a.kt", R"(package a

class Till {
    fun <!undock!>() {}
    fun undock(n: Int) {}
    fun inside() {
        this.<<undock>>()
        this.undock(1)
    }
}

fun both(t: Till) {
    t.<<undock>>()
    t.undock(1)
}

fun other(t: Till) {
    t.undock(1)
}
)"}}},
        {"OverloadsCSharp", {{"a.cs", R"(namespace A;
public class Till {
  public void <!Undock!>() {}
  public void Undock(int n) {}
  void Inside() {
    this.<<Undock>>();
    this.Undock(1);
  }
}
class Use {
  void Both(Till t) {
    t.<<Undock>>();
    t.Undock(1);
  }
  void Other(Till t) {
    t.Undock(1);
  }
}
)"}}},
        {"OverloadsSwift", {{"a.swift", R"(class Till {
  func <!undock!>() {}
  func undock(n: Int) {}
  func inside() {
    self.<~undock~>()
    self.<~undock~>(n: 1)
  }
}
func both(t: Till) {
  t.<~undock~>()
  t.<~undock~>(n: 1)
}
)"}}},
        {"OverloadsCpp", {{"a.hpp", R"(#pragma once
class Till {
public:
  void <!undock!>();
  void undock(int n);
  void inside() {
    this-><<undock>>();
    this-><~undock~>(1);
  }
};
)"}}},
        {"StaticAndInstanceTypeScript", {{"a.ts", R"(export class Till {
  static undock() {}
  <!undock!>() {}
  inside() {
    this.<<undock>>();
    Till.undock();
  }
}
export function both(t: Till) {
  t.<<undock>>();
  Till.undock();
}
)"}}},
        {"StaticAndInstanceRuby",
         {{"a.rb", R"(class Till
  def self.undock
  end

  def <!undock!>
  end
end
)"},
          {"use.rb", R"(def both
  Till.undock
  Till.new.<<undock>>
end

def other
  Till.undock
end
)"}}},
        {"FieldAndMethodJava",
         {{"a/Till.java", R"(package a;
public class Till {
  int undock;
  public int <!undock!>() {
    return this.undock;
  }
  void up() {
    this.undock++;
    if (this.<<undock>>() > 1) { up(); }
  }
  Runnable later() {
    return this::<<undock>>;
  }
}
)"},
          {"a/Low.java", R"(package a;
class Low extends Till {
  int bare() {
    return undock;
  }
}
)"}}},
        {"MethodReferencesJava",
         {{"a/Till.java", R"(package a;
public class Till {
  public int <!undock!>() {
    return 1;
  }
  Till self() {
    return this;
  }
}
)"},
          {"a/Far.java", R"(package a;
class Far {
  public int undock() {
    return 2;
  }
}
)"},
          {"a/Low.java", R"(package a;
class Low extends Till {
  Runnable up() {
    return super::<<undock>>;
  }
}
)"},
          {"a/Use.java", R"(package a;
class Use {
  static final Till MAIN = new Till();
  Till till = new Till();
  Far far = new Far();
  void all(Till t, Far f) {
    run(till::<<undock>>);
    run(this.till::<<undock>>);
    run(t::<<undock>>);
    run(t.self()::<<undock>>);
    run(new Till()::<<undock>>);
    run(MAIN::<<undock>>);
    run(Till::<<undock>>);
    run(far::undock);
    run(f::undock);
    run(Far::undock);
    run(pick()::<~undock~>);
  }
  void run(Runnable r) {}
}
)"}}},
        {"FieldAndMethodPhp", {{"a.php", R"(<?php
namespace A;
class Till {
    private $undock = 1;
    public function <!undock!>() {
        return $this->undock;
    }
    public function up() {
        $this->undock = 2;
        return $this-><<undock>>();
    }
}
)"}}},
        {"FieldAndMethodPhpRead", {{"a.php", R"(<?php
namespace A;
class Till {
    public function <!undock!>() {
        return $this->hasMany(Rope::class);
    }
    public function ropes() {
        return $this-><<undock>>;
    }
}
)"}}},
        {"FieldAndMethodRust",
         {{"Cargo.toml", R"([package]
name = "kit"
version = "0.1.0"
edition = "2021"
)"},
          {"src/lib.rs", R"(pub struct Till {
    undock: String,
}
impl Till {
    pub fn <!undock!>(&self) -> &str {
        &self.undock
    }
    pub fn up(&mut self, s: String) {
        self.undock = s;
        self.<<undock>>();
    }
}
)"}}},
        {"FieldAndMethodJavaField",
         {{"a/Till.java", R"(package a;
public class Till {
  int <!undock!>;
  public int undock() {
    return this.<<undock>>;
  }
  void up() {
    this.<<undock>>++;
    if (this.undock() > 1) { up(); }
  }
}
)"},
          {"a/Use.java", R"(package a;
class Use {
  int reads(Till t) {
    return t.<<undock>>;
  }
}
)"}}},
        {"FieldAndMethodJavaOfABase",
         {{"a/Base.java", R"(package a;
class Base {
  int undock;
}
)"},
          {"a/Till.java", R"(package a;
public class Till extends Base {
  public int <!undock!>() {
    return this.undock;
  }
  int bare() {
    return undock;
  }
  int call() {
    return <<undock>>();
  }
}
)"}}},
        {"FieldAndMethodKotlin", {{"a.kt", R"(package a

class Till {
    private var undock = 1
    fun <!undock!>(): Int {
        return this.undock
    }
    fun up(): Int {
        this.undock = 2
        return this.<<undock>>()
    }
    fun later() = this::<~undock~>
}
)"}}},
        {"FieldAndMethodKotlinCalled", {{"a.kt", R"(package a

class Till {
    val <!undock!>: (Int) -> Int = { 1 }
    fun held() = this.<<undock>>
    fun called(): Int {
        return this.<<undock>>(2)
    }
}
)"}}},
        {"AccessorsRuby",
         {{"a.rb", R"(class Till
  attr_accessor :<!undock!>
end
class Door
  attr_accessor :undock
end
)"},
          {"use.rb", R"(def both
  t = Till.new
  d = Door.new
  t.<<undock>> = d.undock
end

def back
  t = Till.new
  d = Door.new
  d.undock = t.<<undock>>
end

def alone
  t = Till.new
  t.<<undock>> = 1
end

def other
  d = Door.new
  d.undock = 1
end
)"}}},
        {"AccessorsRubyApart",
         {{"a.rb", R"(class Till
  def <~undock~>=(v)
  end

  def <!undock!>
  end
end
)"},
          {"use.rb", R"(def alone
  t = Till.new
  t.<~undock~> = 1
end

def reads
  Till.new.<<undock>>
end
)"}}},
        {"AccessorsTypeScript", {{"a.ts", R"(export class Till {
  get <!undock!>() { return 1; }
  set <<undock>>(n: number) {}
}
export class Door {
  get undock() { return 1; }
  set undock(n: number) {}
}
export function both(t: Till, d: Door) {
  t.<<undock>> = 1;
  d.undock = 1;
}
export function other(d: Door) {
  d.undock = 1;
}
)"}}},
        {"FunctionAndMethodTypeScript",
         {{"a.ts", R"(export function <!log!>(s: string) {}
export class logger { static log(s: string) {} }
)"},
          {"use.ts", R"(import { <<log>>, logger } from './a';
export function both() {
  <<log>>('a');
  logger.log('b');
}
export function other() {
  logger.log('b');
}
)"}}},
        {"FunctionAndMethodKotlin", {{"a.kt", R"(package a

fun <!log!>() {}
object logs { fun log() {} }

fun both() {
    <<log>>()
    logs.log()
}

fun other() {
    logs.log()
}
)"}}},
        {"FunctionAndMethodRust",
         {{"Cargo.toml", R"([package]
name = "kit"
version = "0.1.0"
edition = "2021"
)"},
          {"src/lib.rs", R"(pub fn <!log!>() {}
pub mod logger { pub fn log() {} }
pub struct logs;
impl logs { pub fn log(&self) {} }
pub fn both(o: logs) {
    <<log>>();
    logger::log();
    o.log();
}
pub fn other() {
    logger::log();
}
)"}}},
        {"FunctionAndMethodCpp",
         {{"a.hpp", R"(#pragma once
void <!log!>();
namespace logger { void log(); }
struct logs { void log(); };
)"},
          {"use.cpp", R"(#include "a.hpp"
void both(logs& o) {
  <<log>>();
  logger::log();
  o.log();
}
void other() {
  logger::log();
}
)"}}},
        {"FunctionAndMethodPython", {{"a.py", R"(def <!log!>():
    pass


class logger:
    def log(self):
        pass


def both(o: logger):
    <<log>>()
    o.log()


def other(o: logger):
    o.log()
)"}}},
        {"WhatABlockRunsOnKotlin",
         {{"a/Till.kt", "package a\nclass Till { fun <!undock!>() = 1 }\n"},
          {"a/Top.kt", R"(package a
fun undock() = 2
fun a(t: Till) = with(t) { <<undock>>() }
fun b() = undock()
fun c(t: Till) = t.run { <<undock>>() }
fun e(s: String) = with(s) { undock() }
fun g(p: lib.Pier) = with(p.crane) { <~undock~>() }
fun h(t: Till) = t.let { undock() }
)"}}},
        {"FunctionBesideWhatABlockRunsOnKotlin",
         {{"a/Till.kt", "package a\nclass Till { fun undock() = 1 }\n"}, {"a/Top.kt", R"(package a
fun <!undock!>() = 2
fun a(t: Till) = with(t) { undock() }
fun b() = <<undock>>()
fun e(s: String) = with(s) { <<undock>>() }
fun g(p: lib.Pier) = with(p.crane) { <~undock~>() }
)"}}},
        {"CompanionKotlin", {{"a/Till.kt", R"(package a
class Till {
  fun undock() = 2
  fun go() = Companion.<<undock>>("x")
  companion object { fun <!undock!>(s: String) = 1 }
}
)"}}},
        {"CompanionWithANameKotlin", {{"a/Gate.kt", R"(package a
class Gate {
  fun go() = Factory.<~undock~>()
  companion object Factory { fun <!undock!>() = 1 }
}
class Other { fun undock() = 2 }
)"}}},
    };
    return kCases;
}

class EngineMcpRivalMembers : public MarkedRenames {};

TEST_P(EngineMcpRivalMembers, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpRivalMembers, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

} // namespace
} // namespace ulsp::test
