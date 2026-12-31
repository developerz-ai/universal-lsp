// A type that code names by its full name alone, with the package, the module or an import's
// prefix before it: every such place is a use, by an edge or as unexplained. "None found" there
// sends a rename off that breaks the code.
#include "name_uses_fixture.hpp"

#include <ostream>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

struct Qualified {
    std::string name;
    Files files;
    std::string symbol;
    /// `path:line`, 1-based: every use of the symbol but its definition.
    std::set<std::string> uses;
};

void PrintTo(const Qualified& q, std::ostream* out) {
    *out << q.name;
}

class QualifiedUses : public NameUses, public testing::WithParamInterface<Qualified> {};

TEST_P(QualifiedUses, AreTold) {
    load(GetParam().files);
    EXPECT_EQ(told(GetParam().symbol), GetParam().uses);
}

const Files kJava{
    {"p1/Base.java", "package p1;\npublic class Base {\n  public static int make() { return 1; }\n"
                     "  public static class Inner {}\n}\n"},
    {"p1/Mark.java", "package p1;\npublic @interface Mark {}\n"},
    {"p1/Oops.java", "package p1;\npublic class Oops extends RuntimeException {}\n"},
    {"p2/Ext.java", "package p2;\nclass Ext extends p1.Base {}\n"},
    {"p2/Val.java", "package p2;\n@p1.Mark\nclass Val {\n  p1.Base field;\n"
                    "  int a(p1.Base x) { return 1; }\n  Object b() { return new p1.Base(); }\n"
                    "  boolean d(Object o) { return o instanceof p1.Base; }\n"
                    "  java.util.List<p1.Base> e() { return null; }\n"
                    "  void g() { try { } catch (p1.Oops x) { } }\n"
                    "  Object h() { return p1.Base.class; }\n"
                    "  Object i(Object o) { return (p1.Base) o; }\n"
                    "  java.util.function.Supplier<Object> j() { return p1.Base::new; }\n"
                    "  p1.Base.Inner k;\n}\n"}};

const Files kKotlin{
    {"p1/Base.kt", "package p1\nopen class Base\ninterface Shape\nannotation class Mark\n"
                   "fun make(): Int { return 1 }\n"},
    {"p2/Use.kt",
     "package p2\nclass Ext : p1.Base()\nclass Impl : p1.Shape\n@p1.Mark\nclass Val {\n"
     "  val f: p1.Base? = null\n  fun a(): Any { return p1.Base() }\n"
     "  fun b(o: Any): Boolean { return o is p1.Base }\n"
     "  fun c(): List<p1.Base>? { return null }\n"
     "  fun g(): Any { return p1.Base::class }\n"
     "  fun i(): Any { return p1.make() }\n}\n"}};

const Files kDart{{"lib/base.dart", "class Base {}\nabstract class Shape {}\nint top() => 1;\n"},
                  {"lib/use.dart",
                   "import 'base.dart' as p1;\nclass Ext extends p1.Base {}\n"
                   "class Impl implements p1.Shape {}\nclass Val {\n  p1.Base f = p1.Base();\n"
                   "  bool d(Object o) => o is p1.Base;\n  List<p1.Base>? e() => null;\n"
                   "  int g() => p1.top();\n}\n"}};

const Files kScala{{"p1/Base.scala", "package p1\nclass Base\n"},
                   {"p2/Use.scala", "package p2\nclass Ext extends p1.Base\nclass Val {\n"
                                    "  val f: p1.Base = new p1.Base\n"
                                    "  def d(o: Any) = o.isInstanceOf[p1.Base]\n}\n"}};

const std::vector<Qualified> kQualified{
    {"Java_class",
     kJava,
     "p1/Base.java:Base",
     {"p2/Ext.java:2", "p2/Val.java:4", "p2/Val.java:5", "p2/Val.java:6", "p2/Val.java:7",
      "p2/Val.java:8", "p2/Val.java:10", "p2/Val.java:11", "p2/Val.java:12", "p2/Val.java:13"}},
    {"Java_exception", kJava, "p1/Oops.java:Oops", {"p2/Val.java:9"}},
    {"Java_annotation", kJava, "p1/Mark.java:Mark", {"p2/Val.java:2"}},
    {"Java_nested", kJava, "p1/Base.java:Base.Inner", {"p2/Val.java:13"}},
    // `java.util.List` is the platform's, whatever this one is called.
    {"Java_another_package",
     {{"p3/List.java", "package p3;\npublic class List {}\n"},
      {"p2/Use.java",
       "package p2;\nclass Use { java.util.List<String> a; ext.List b; p3.List c; }\n"
       "class Off { java.util.List<String> a; ext.List b; }\n"}},
     "p3/List.java:List",
     {"p2/Use.java:2"}},
    // Nothing uses what they bring, and each breaks when the class has another name.
    {"Java_import",
     {{"p1/Base.java",
       "package p1;\npublic class Base {\n  public static int make() { return 1; }\n"
       "  public static class Inner {}\n}\n"},
      {"p2/A.java", "package p2;\nimport p1.Base;\nclass A {}\n"},
      {"p2/B.java", "package p2;\nimport p1.Base.Inner;\nclass B {}\n"},
      {"p2/C.java", "package p2;\nimport static p1.Base.make;\nclass C {}\n"},
      {"p2/D.java", "package p2;\nimport static p1.Base.*;\nclass D {}\n"}},
     "p1/Base.java:Base",
     {"p2/A.java:2", "p2/B.java:2", "p2/C.java:2", "p2/D.java:2"}},
    {"Kotlin_import",
     {{"p1/Base.kt", "package p1\nclass Base { class Inner }\n"},
      {"p2/A.kt", "package p2\nimport p1.Base\n"},
      {"p2/B.kt", "package p2\nimport p1.Base.Inner\n"},
      {"p2/C.kt", "package p2\nimport p1.Base as Other\n"}},
     "p1/Base.kt:Base",
     {"p2/A.kt:2", "p2/B.kt:2", "p2/C.kt:2"}},
    {"Java_longer_package",
     {{"com/acme/Base.java", "package com.acme;\npublic class Base {}\n"},
      {"com/Use.java", "package com;\nclass Use { com.acme.Base a; }\n"}},
     "com/acme/Base.java:Base",
     {"com/Use.java:2"}},
    {"Kotlin_class",
     kKotlin,
     "p1/Base.kt:Base",
     {"p2/Use.kt:2", "p2/Use.kt:6", "p2/Use.kt:7", "p2/Use.kt:8", "p2/Use.kt:9", "p2/Use.kt:10"}},
    {"Kotlin_interface", kKotlin, "p1/Base.kt:Shape", {"p2/Use.kt:3"}},
    {"Kotlin_annotation", kKotlin, "p1/Base.kt:Mark", {"p2/Use.kt:4"}},
    {"Kotlin_function", kKotlin, "p1/Base.kt:make", {"p2/Use.kt:11"}},
    {"Kotlin_of_Java",
     {{"p1/Base.java", "package p1;\npublic class Base {}\n"},
      {"p2/Use.kt", "package p2\nclass Ext : p1.Base()\n"}},
     "p1/Base.java:Base",
     {"p2/Use.kt:2"}},
    {"Dart_class",
     kDart,
     "lib/base.dart:Base",
     {"lib/use.dart:2", "lib/use.dart:5", "lib/use.dart:6", "lib/use.dart:7"}},
    {"Dart_interface", kDart, "lib/base.dart:Shape", {"lib/use.dart:3"}},
    {"Dart_function", kDart, "lib/base.dart:top", {"lib/use.dart:8"}},
    {"Dart_another_prefix",
     {{"lib/base.dart", "class Base {}\n"},
      {"lib/other.dart", "class Base {}\n"},
      {"lib/use.dart", "import 'base.dart' as p1;\nimport 'other.dart' as p2;\n"
                       "p1.Base a = p1.Base();\np2.Base b = p2.Base();\n"}},
     "lib/base.dart:Base",
     {"lib/use.dart:3"}},
    {"Scala_class",
     kScala,
     "p1/Base.scala:Base",
     {"p2/Use.scala:2", "p2/Use.scala:4", "p2/Use.scala:5"}},
    {"Swift_module",
     {{"Package.swift", "// swift-tools-version:5.9\nimport PackageDescription\n"
                        "let package = Package(name: \"P\", targets: [.target(name: \"P1\"), "
                        ".target(name: \"P2\", dependencies: [\"P1\"])])\n"},
      {"Sources/P1/Base.swift", "open class Base { public init() {} }\n"},
      {"Sources/P2/Use.swift", "import P1\nclass Ext: P1.Base {}\nclass Val {\n"
                               "  var f: P1.Base = P1.Base()\n"
                               "  func e() -> [P1.Base] { return [] }\n}\n"}},
     "Sources/P1/Base.swift:Base",
     {"Sources/P2/Use.swift:2", "Sources/P2/Use.swift:4", "Sources/P2/Use.swift:5"}},
    {"Go_package",
     {{"go.mod", "module ex.com/m\ngo 1.21\n"},
      {"p1/base.go", "package p1\ntype Base struct{}\n"},
      {"p2/use.go", "package p2\nimport \"ex.com/m/p1\"\ntype Ext struct{ p1.Base }\n"
                    "func e(o any) []p1.Base { return nil }\n"}},
     "p1/base.go:Base",
     {"p2/use.go:3", "p2/use.go:4"}},
    {"Rust_path",
     {{"Cargo.toml", "[package]\nname = \"m\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
      {"src/lib.rs", "mod p1;\nmod p2;\n"},
      {"src/p1.rs", "pub struct Base;\n"},
      {"src/p2.rs", "pub struct Val { f: crate::p1::Base }\n"
                    "fn e() -> Vec<super::p1::Base> { vec![crate::p1::Base] }\n"}},
     "src/p1.rs:Base",
     {"src/p2.rs:1", "src/p2.rs:2"}},
    {"Python_module",
     {{"p1/__init__.py", ""},
      {"p1/base.py", "class Base:\n    pass\n"},
      {"use.py", "import p1.base\nclass Ext(p1.base.Base):\n    f: p1.base.Base = None\n"
                 "def d(o):\n    return isinstance(o, p1.base.Base)\n"}},
     "p1/base.py:Base",
     {"use.py:2", "use.py:3", "use.py:5"}},
    {"Typescript_namespace",
     {{"base.ts", "export class Base {}\n"},
      {"use.ts", "import * as p1 from './base';\nclass Ext extends p1.Base {}\n"
                 "let f: p1.Base = new p1.Base();\nlet z: import('./base').Base;\n"}},
     "base.ts:Base",
     {"use.ts:2", "use.ts:3", "use.ts:4"}},
    {"Cpp_namespace",
     {{"base.hpp", "namespace p1 { struct Base {}; }\n"},
      {"use.cpp", "#include \"base.hpp\"\nstruct Ext : p1::Base {};\np1::Base* d();\n"}},
     "base.hpp:p1::Base",
     {"use.cpp:2", "use.cpp:3"}},
    {"Ruby_module",
     {{"base.rb", "module P1\n  class Base; end\nend\n"},
      {"use.rb", "class Ext < P1::Base; end\ndef d(o) = o.is_a?(P1::Base)\n"}},
     "base.rb:P1::Base",
     {"use.rb:1", "use.rb:2"}},
    {"Haskell_module",
     {{"P1/Base.hs", "module P1.Base where\ndata Base = MkBase Int\n"},
      {"Use.hs", "module Use where\nimport qualified P1.Base\nimport qualified P1.Base as B\n"
                 "f :: P1.Base.Base -> Int\nf _ = 1\ng :: B.Base -> Int\ng _ = 1\n"
                 "h::B.Base -> Int\nh _ = 1\n"}},
     "P1/Base.hs:Base",
     {"Use.hs:4", "Use.hs:6", "Use.hs:8"}},
    {"Julia_module",
     {{"base.jl", "module P1\nabstract type Base end\nend\n"},
      {"use.jl", "include(\"base.jl\")\nimport .P1\nstruct Ext <: P1.Base end\n"
                 "f(x::P1.Base) = 1\n"}},
     "base.jl:Base",
     {"use.jl:3", "use.jl:4"}},
    {"Perl_package",
     {{"P1/Base.pm", "package P1::Base;\nsub top { return 1; }\n1;\n"},
      {"use.pl", "use P1::Base;\nsub g { return P1::Base::top(); }\n"}},
     "P1/Base.pm:top",
     {"use.pl:2"}},
    {"Erlang_module",
     {{"src/base.erl", "-module(base).\n-export([top/0]).\ntop() -> 1.\n"},
      {"src/use.erl", "-module(use).\n-export([g/0]).\ng() -> base:top().\n"
                      "h() -> fun base:top/0.\n"}},
     "src/base.erl:top",
     {"src/base.erl:2", "src/use.erl:3", "src/use.erl:4"}},
};

INSTANTIATE_TEST_SUITE_P(Languages, QualifiedUses, testing::ValuesIn(kQualified),
                         [](const auto& q) { return q.param.name; });

} // namespace
} // namespace ulsp::test
