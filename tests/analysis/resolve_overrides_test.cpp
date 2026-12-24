// Which method a method overrides or implements (resolve/overrides.hpp): certain where the
// language's own rule is met, `heuristic` where the types are not told apart, and nothing
// where there is no override at all.
#include "project.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges_of(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// The overrides in `edges`, "Fake.step>Port.step" each and "?" behind a guess, in order.
std::string overrides(const std::string& edges) {
    std::string out;
    std::istringstream lines(edges);
    const auto name = [](std::string_view end) { return end.substr(end.find(':') + 1); };
    for (std::string line; std::getline(lines, line);) {
        const auto kind = line.find(" -overrides[");
        if (kind == std::string::npos) {
            continue;
        }
        const auto arrow = line.find("]-> ", kind);
        out += out.empty() ? "" : " ";
        out += name(std::string_view(line).substr(0, kind));
        out += ">";
        out += name(std::string_view(line).substr(arrow + 4));
        out += line.find("[resolved]", kind) == kind + 11 ? "" : "?";
    }
    return out;
}

struct Case {
    std::string why;
    Files files;
    std::string wanted;
};

void expect(const std::vector<Case>& cases) {
    for (const auto& [why, files, wanted] : cases) {
        const auto edges = edges_of(files);
        EXPECT_EQ(overrides(edges), wanted) << why << "\n" << edges;
    }
}

TEST(Overrides, AMethodOfAProvenBaseInEveryLanguage) {
    expect({
        {"python",
         {{"port.py", "class Port:\n    def step(self): ...\n    def stop(self): ...\n"},
          {"fake.py", "from port import Port\nclass Fake(Port):\n    def step(self): ...\n"}},
         "Fake.step>Port.step"},
        {"typescript",
         {{"port.ts", "export interface Port { step(): void; name: string }\n"},
          {"fake.ts", "import { Port } from './port';\n"
                      "export class Fake implements Port { step() {} name = '' }\n"}},
         "Fake.name>Port.name Fake.step>Port.step"},
        {"javascript",
         {{"a.js", "class Port { step() {} }\nclass Fake extends Port { step() {} }\n"}},
         "Fake.step>Port.step"},
        {"php",
         {{"a.php", "<?php\ninterface Port { public function step(): void; }\n"
                    "class Fake implements Port { public function step(): void {} }\n"}},
         "Fake::step>Port::step"},
        {"ruby",
         {{"port.rb", "class Port\n  def step; end\nend\n"},
          {"fake.rb", "require_relative 'port'\nclass Fake < Port\n  def step; end\nend\n"}},
         "Fake::step>Port::step"},
        {"java",
         {{"p/Port.java", "package p;\npublic interface Port { void step(int n); }\n"},
          {"p/Fake.java", "package p;\nclass Fake implements Port {\n"
                          "  public void step(int n) {}\n}\n"}},
         "Fake.step>Port.step"},
        {"kotlin",
         {{"a.kt", "interface Port {\n    val name: String\n    fun step(n: Int)\n}\n"
                   "class Fake : Port {\n    override val name = \"\"\n"
                   "    override fun step(n: Int) {}\n}\n"}},
         "Fake.name>Port.name Fake.step>Port.step"},
        {"csharp",
         {{"a.cs", "interface IPort { void Step(int n); string Name { get; } }\n"
                   "class Fake : IPort { public void Step(int m) {} "
                   "public string Name => \"\"; }\n"}},
         "Fake.Name>IPort.Name Fake.Step>IPort.Step"},
        {"swift",
         {{"a.swift", "protocol Port {\n    func step(by n: Int)\n}\n"
                      "class Fake: Port {\n    func step(by m: Int) {}\n}\n"}},
         "Fake.step>Port.step"},
        {"cpp",
         {{"port.hpp", "struct Port { virtual void step(int n) = 0; };\n"},
          {"fake.cpp", "#include \"port.hpp\"\nstruct Fake : Port { void step(int) override; };\n"
                       "void Fake::step(int) {}\n"}},
         "Fake::step>Port::step"},
        {"rust",
         {{"src/lib.rs", "pub mod port;\nuse port::Port;\nstruct Fake;\n"
                         "impl Port for Fake { fn step(&self) {} }\n"},
          {"src/port.rs", "pub trait Port { fn step(&self); }\n"}},
         "Fake::step>Port::step"},
        {"dart",
         {{"a.dart", "abstract class Port {\n  void step();\n}\n"
                     "class Fake implements Port {\n  void step() {}\n}\n"}},
         "Fake.step>Port.step"},
    });
}

// The nearest one on each way up; what is above that, that one overrides.
TEST(Overrides, TheNearestOnEachWayUp) {
    expect({
        {"a chain",
         {{"a.py", "class A:\n    def f(self): ...\nclass B(A):\n    def f(self): ...\n"
                   "class C(B):\n    pass\nclass D(C):\n    def f(self): ...\n"}},
         "B.f>A.f D.f>B.f"},
        {"several bases",
         {{"a.ts", "interface P { f(): void }\ninterface Q { f(): void }\n"
                   "class B { f() {} }\nclass D extends B implements P, Q { f() {} }\n"}},
         "D.f>B.f D.f>P.f D.f>Q.f"},
        {"one base by two ways",
         {{"a.py", "class T:\n    def f(self): ...\nclass L(T): ...\nclass R(T): ...\n"
                   "class D(L, R):\n    def f(self): ...\n"}},
         "D.f>T.f"},
        {"interfaces of interfaces",
         {{"A.java", "interface A { void f(); }\ninterface B extends A { void f(); }\n"
                     "class C implements B { public void f() {} }\n"}},
         "B.f>A.f C.f>B.f"},
    });
}

TEST(Overrides, OverloadsAreToldApartByWhatTheyTake) {
    expect({
        {"java",
         {{"A.java", "class A { void f(int n) {} void f(String s) {} void f() {} }\n"
                     "class B extends A { void f(String t) {} void f(long n) {} }\n"
                     "class C extends B { void f(int n) {} }\n"}},
         "B.f>A.f C.f>A.f"},
        {"csharp",
         {{"a.cs", "class A { public virtual void F(int n) {} public virtual void F(string s) {} "
                   "public virtual void F(ref int n) {} }\n"
                   "class B : A { public override void F(string t) {} }\n"}},
         "B.F>A.F"},
        {"swift: the labels",
         {{"a.swift", "protocol P {\n    func f(to n: Int)\n    func f(from n: Int)\n}\n"
                      "class B: P {\n    func f(from n: Int) {}\n    func f(at n: Int) {}\n}\n"}},
         "B.f>P.f"},
        {"cpp: a const",
         {{"a.cpp", "struct A { virtual void f() const; virtual void f(int); };\n"
                    "struct B : A { void f(); };\nstruct C : A { void f() const; };\n"}},
         "C::f>A::f"},
    });
}

// `T` is what the subclass says it is. The word `override` says that there is one: with every
// base known and one method it can be, it is that.
TEST(Overrides, ATypeParameterIsAGuessUnlessOneMethodCanBeMeant) {
    const std::string java = "interface Repo<T> { void save(T item); }\nclass User {}\n"
                             "class Users implements Repo<User> { ";
    expect({
        {"java", {{"A.java", java + "public void save(User u) {} }\n"}}, "Users.save>Repo.save?"},
        {"java, said",
         {{"A.java", java + "@Override public void save(User u) {} }\n"}},
         "Users.save>Repo.save"},
        {"java, a base that is not here",
         {{"A.java",
           "interface Repo<T> { void save(T item); }\nclass User {}\n"
           "class Users implements Repo<User>, Gone { @Override public void save(User u) {} }\n"}},
         "Users.save>Repo.save?"},
        {"java, two it can be",
         {{"A.java", "class User {}\nclass Repo<T, K> { void f(T item) {} void f(K key) {} }\n"
                     "class Users extends Repo<User, User> { @Override void f(User u) {} }\n"}},
         "Users.f>Repo.f? Users.f>Repo.f?"},
        {"kotlin",
         {{"a.kt", "interface Repo<T> {\n    fun save(item: T)\n}\nclass User\n"
                   "class Users : Repo<User> {\n    override fun save(item: User) {}\n}\n"}},
         "Users.save>Repo.save"},
        {"csharp",
         {{"a.cs", "interface IRepo<T> { void Save(T item); }\nclass User {}\n"
                   "class Users : IRepo<User> { public void Save(User u) {} }\n"}},
         "Users.Save>IRepo.Save?"},
    });
}

// A type of the same name in another package is another type.
TEST(Overrides, TypesAreThoseEachFileNames) {
    const auto files = [](const std::string& import) {
        return Files{{"a/Item.java", "package a;\npublic class Item {}\n"},
                     {"b/Item.java", "package b;\npublic class Item {}\n"},
                     {"a/Port.java", "package a;\npublic interface Port { void put(Item i); }\n"},
                     {"c/Fake.java", "package c;\nimport a.Port;\nimport " + import +
                                         ".Item;\nclass Fake implements Port {\n"
                                         "  public void put(Item i) {}\n}\n"}};
    };
    expect({{"the same", files("a"), "Fake.put>Port.put"}, {"another", files("b"), ""}});
}

TEST(Overrides, WhatIsNoOverride) {
    expect({
        {"duck typing",
         {{"a.py", "class Port:\n    def step(self): ...\n"
                   "class Duck:\n    def step(self): ...\n"}},
         ""},
        {"duck typing in Ruby",
         {{"a.rb", "class Port\n  def step; end\nend\n"
                   "class Duck\n  def step; end\nend\n"}},
         ""},
        {"a base that is not here",
         {{"a.py", "from gone import Port\nclass Fake(Port):\n"
                   "    def step(self): ...\nclass Port2:\n"
                   "    def step(self): ...\n"}},
         ""},
        {"constructors",
         {{"a.py", "class A:\n    def __init__(self): ...\nclass B(A):\n"
                   "    def __init__(self): ...\n"}},
         ""},
        {"a name of one class",
         {{"a.py", "class A:\n    def __f(self): ...\nclass B(A):\n"
                   "    def __f(self): ...\n"}},
         ""},
        {"private and static in Java",
         {{"A.java",
           "class A { private void p() {} static void s() {} final void f() {} void v() {} }\n"
           "class B extends A { void p() {} static void s() {} void v() {} }\n"}},
         "B.v>A.v"},
        {"another package's own",
         {{"a/A.java", "package a;\npublic class A { void f() {} public void g() {} }\n"},
          {"b/B.java", "package b;\nimport a.A;\nclass B extends A {\n"
                       "  void f() {}\n  public void g() {}\n}\n"}},
         "B.g>A.g"},
        {"no virtual function",
         {{"a.cpp", "struct A { void f(); virtual void g(); ~A(); };\n"
                    "struct B : A { void f(); void g(); ~B(); };\n"}},
         "B::g>A::g"},
        {"C# hides without the word",
         {{"a.cs", "interface IPort { void F(); }\n"
                   "class A : IPort { public virtual void F() {} public virtual void G() {} }\n"
                   "class B : A { public new void F() {} public override void G() {} }\n"}},
         "A.F>IPort.F B.G>A.G"},
        {"an extension is no member",
         {{"a.kt", "open class A\nfun A.f() {}\nclass B : A() {\n    fun f() {}\n}\n"}},
         ""},
        {"an instance's and a class's",
         {{"a.ts", "class A { static f() {} g() {} static h() {} }\n"
                   "class B extends A { f() {} static g() {} static h() {} }\n"}},
         "B.h>A.h"},
    });
}

TEST(Overrides, APartOfAPartialClassIsAGuess) {
    expect({
        {"the other part names the base",
         {{"Port.cs", "interface IPort { void Step(); }\n"},
          {"Fake.cs", "partial class Fake : IPort { }\n"},
          {"Fake.Steps.cs", "partial class Fake { public void Step() {} }\n"}},
         "Fake.Step>IPort.Step?"},
        {"each method of that part",
         {{"Port.cs", "interface IPort { void Step(); void Halt(); }\n"},
          {"Fake.cs", "partial class Fake : IPort { }\n"},
          {"Fake.Steps.cs",
           "partial class Fake { public void Halt() {} public void Step() {} }\n"}},
         "Fake.Halt>IPort.Halt? Fake.Step>IPort.Step?"},
        {"the base is in parts",
         {{"A.cs", "abstract partial class A { public abstract void F(); }\n"},
          {"A.More.cs", "abstract partial class A { public void G() {} }\n"},
          {"B.cs", "class B : A { public override void F() {} }\n"}},
         "B.F>A.F?"},
        {"alone",
         {{"Fake.cs",
           "class Fake { public void Step() {} }\nclass Other { public void Step() {} }\n"}},
         ""},
    });
}

// `extension Fake: Port` has what Fake promised.
TEST(Overrides, ASwiftExtensionImplementsAProtocol) {
    expect({{"in the extension",
             {{"a.swift", "protocol Port {\n    func step()\n}\nclass Fake {}\n"
                          "extension Fake: Port {\n    func step() {}\n}\n"}},
             "Fake.step>Port.step"}});
}

TEST(Overrides, RubyAsksItsAncestors) {
    expect({
        {"a module it includes",
         {{"a.rb", "module Loud\n  def step; end\nend\nclass Port\n"
                   "  def step; end\nend\nclass Fake < Port\n"
                   "  include Loud\n  def step; end\nend\n"}},
         "Fake::step>Loud::step"},
        {"one that is not here does not come between",
         {{"a.rb", "class Port\n  def step; end\nend\nclass Fake < Port\n  include Gone\n"
                   "  def step; end\nend\n"}},
         "Fake::step>Port::step"},
        {"under a condition",
         {{"a.rb", "module Loud\n  def step; end\nend\nclass Fake\n"
                   "  include Loud if ENV['x']\n  def step; end\nend\n"}},
         "Fake::step>Loud::step?"},
        {"under a condition, and what is behind it",
         {{"a.rb", "module Loud\n  def step; end\nend\nclass Port\n  def step; end\nend\n"
                   "class Fake < Port\n  include Loud if ENV['x']\n  def step; end\nend\n"}},
         "Fake::step>Loud::step? Fake::step>Port::step"},
        {"a class that another file opens again",
         {{"a.rb", "class Port\n  def step; end\nend\nclass Fake < Port\nend\n"},
          {"b.rb", "class Fake\n  def step; end\nend\n"}},
         "Fake::step>Port::step?"},
        {"a class's own",
         {{"a.rb", "class Port\n  def self.make; end\n  def step; end\nend\n"
                   "class Fake < Port\n  def self.make; end\n  def self.step; end\nend\n"}},
         "Fake::make>Port::make"},
    });
}

// `super` runs what the method overrides: two lookups read one order of ancestors, and where the
// call is certain the edge is there, as certain.
TEST(Overrides, WhatSuperCertainlyCallsIsCertainlyOverridden) {
    const std::string port = "class Port\n  def self.make; end\n  def step; end\nend\n";
    const std::string loud = "module Loud\n  def step; super; end\nend\n";
    const std::string fake = "class Fake < Port\n  def self.make; super; end\n"
                             "  def step; super; end\nend\n";
    const std::string python = "class T:\n    def step(self): ...\nclass L(T):\n"
                               "    def step(self): super().step()\nclass R(T):\n"
                               "    def step(self): super().step()\n";
    for (const auto& [files, certain] : std::vector<std::pair<Files, std::size_t>>{
             {{{"a.rb", port + fake}}, 2},
             {{{"a.rb", port + "module Loud\n  def step; end\nend\nclass Fake < Port\n"
                               "  include Loud\n  def step; super; end\nend\n"}},
              1},
             {{{"a.rb", port + loud + fake}, {"b.rb", "Fake.include(Loud)\n"}}, 1},
             {{{"a.rb", port + fake}, {"b.rb", "class Port\n  def halt; end\nend\n"}}, 0},
             {{{"a.py", python}}, 2},
             {{{"a.py", python + "class D(L, R):\n    def step(self): super().step()\n"}}, 2},
         }) {
        const auto edges = edges_of(files);
        std::size_t found = 0;
        std::istringstream lines(edges);
        const std::string call = " -calls[resolved]-> ";
        for (std::string line; std::getline(lines, line);) {
            if (const auto at = line.find(call); at != std::string::npos) {
                ++found;
                const auto same = line.replace(at, call.size(), " -overrides[resolved]-> ") + "\n";
                EXPECT_NE(edges.find(same), std::string::npos) << same << "not in\n" << edges;
            }
        }
        EXPECT_GE(found, certain) << edges;
    }
}

// ---- Go

const std::string kPort =
    "package port\n\nimport \"io\"\n\ntype Item struct{}\n\ntype Port interface {\n"
    "\tStep(n int, i Item) error\n\tTo(w io.Writer)\n}\n";

std::string go_fake(const std::string& methods) {
    return "package fake\n\nimport (\n\t\"io\"\n\tstore \"example.com/m/port\"\n)\n\n"
           "type Item struct{}\ntype Fake struct{}\n\nvar _ io.Writer\nvar _ store.Item\n\n" +
           methods;
}

std::string go(const std::string& methods) {
    return overrides(edges_of({{"go.mod", "module example.com/m\n"},
                               {"port/port.go", kPort},
                               {"fake/fake.go", go_fake(methods)}}));
}

TEST(Overrides, GoNeedsEveryMethodWithTheSameTypes) {
    const std::string to = "func (f *Fake) To(out io.Writer) {}\n";
    EXPECT_EQ(go("func (f *Fake) Step(a int, b store.Item) error { return nil }\n" + to),
              "Fake.Step>Port.Step Fake.To>Port.To");
    EXPECT_EQ(go("func (f *Fake) Step(a int, b store.Item) error { return nil }\n"), "");
    EXPECT_EQ(go("func (f *Fake) Step(a int) error { return nil }\n" + to), "");
    EXPECT_EQ(go("func (f *Fake) Step(a int, b store.Item) {}\n" + to), "");
    EXPECT_EQ(go("func (f *Fake) Step(a string, b store.Item) error { return nil }\n" + to), "");
    // Its own Item, which an alias may make the other one.
    EXPECT_EQ(go("func (f *Fake) Step(a int, b Item) error { return nil }\n" + to),
              "Fake.Step>Port.Step? Fake.To>Port.To?");
}

TEST(Overrides, GoReadsWhatIsEmbedded) {
    const std::string ports = "package p\n\ntype A interface {\n\tF()\n}\n\ntype B interface {\n"
                              "\tA\n\tG()\n}\n\n";
    expect({
        {"in the interface",
         {{"go.mod", "module m\n"},
          {"a.go", ports + "type T struct{}\n\nfunc (t T) F() {}\nfunc (t T) G() {}\n"}},
         "T.F>A.F T.G>B.G"},
        {"one is missing",
         {{"go.mod", "module m\n"}, {"a.go", ports + "type T struct{}\n\nfunc (t T) G() {}\n"}},
         ""},
        {"in the type",
         {{"go.mod", "module m\n"},
          {"a.go",
           ports + "type Base struct{}\n\nfunc (b Base) F() {}\n\ntype T struct {\n\tBase\n}\n\n"
                   "func (t T) G() {}\n"}},
         "Base.F>A.F T.G>B.G"},
        {"what a library asks for is not known",
         {{"go.mod", "module m\n"},
          {"a.go", "package p\n\nimport \"fmt\"\n\ntype A interface {\n\tfmt.Stringer\n\tF()\n}\n\n"
                   "type T struct{}\n\nfunc (t T) F() {}\n"}},
         "T.F>A.F?"},
        {"each package has its own small ones",
         {{"go.mod", "module m\n"},
          {"p/a.go", "package p\n\ntype A interface {\n\tf()\n}\n"},
          {"q/b.go", "package q\n\ntype T struct{}\n\nfunc (t T) f() {}\n"}},
         ""},
    });
}

// ---- how much, and what a save changes

TEST(Overrides, ACycleOfBasesEnds) {
    std::string text;
    for (int i = 0; i < 30; ++i) {
        text += "class C" + std::to_string(i) + "(C" + std::to_string((i + 1) % 30) + ", C" +
                std::to_string((i + 7) % 30) + "):\n    pass\n";
    }
    text += "class D(C3):\n    def f(self): ...\nclass E:\n    def f(self): ...\n";
    EXPECT_EQ(overrides(edges_of({{"a.py", text}})), "");
}

// Each save changes what the other file's method overrides: the graph has then what a fresh
// one has.
TEST(Overrides, ASaveOfTheBaseReachesTheOverrider) {
    struct Saved {
        std::string why;
        Files files;
        std::string path;
        std::string text;
        std::string before;
        std::string after;
    };

    const std::string fake = "package p;\nclass Fake extends Port { void step(int n) {} }\n";
    const Files java{{"p/Port.java", "package p;\nclass Port { void step(int n) {} }\n"},
                     {"p/Fake.java", fake}};
    const Files cpp{{"a.hpp", "struct A { virtual void f(); };\n"},
                    {"b.cpp", "#include \"a.hpp\"\nstruct B : A { void f(); };\n"}};
    const std::string cs = "class B : A { public override void F() {} }\n";
    const Files go{{"go.mod", "module m\n"},
                   {"p/a.go", "package p\n\ntype A interface {\n\tF()\n}\n"},
                   {"p/t.go", "package p\n\ntype T struct{}\n\nfunc (t T) F() {}\n"}};
    for (const auto& s : std::vector<Saved>{
             {"another overload", java, "p/Port.java",
              "package p;\nclass Port { void step(long n) {} }\n", "Fake.step>Port.step", ""},
             {"final", java, "p/Port.java",
              "package p;\nclass Port { final void step(int n) {} }\n", "Fake.step>Port.step", ""},
             {"private", java, "p/Port.java",
              "package p;\nclass Port { private void step(int n) {} }\n", "Fake.step>Port.step",
              ""},
             {"renamed", java, "p/Port.java", "package p;\nclass Port { void go(int n) {} }\n",
              "Fake.step>Port.step", ""},
             {"a class between", java, "p/Port.java",
              "package p;\nclass Port extends Top { }\nclass Top { void step(int n) {} }\n",
              "Fake.step>Port.step", "Fake.step>Top.step"},
             {"virtual no more", cpp, "a.hpp", "struct A { void f(); };\n", "B::f>A::f", ""},
             {"a part comes",
              {{"A.cs", "class A { public virtual void F() {} }\n"}, {"B.cs", cs}},
              "A.cs",
              "partial class A { }\npartial class A { public virtual void F() {} }\n",
              "B.F>A.F",
              "B.F>A.F?"},
             {"Go: the interface asks for more", go, "p/a.go",
              "package p\n\ntype A interface {\n\tF()\n\tG()\n}\n", "T.F>A.F", ""},
             {"Go: and the type has it", go, "p/a.go",
              "package p\n\ntype A interface {\n\tF()\n\tG()\n}\n\nfunc (t T) G() {}\n", "T.F>A.F",
              "T.G>A.G T.F>A.F"},
         }) {
        SCOPED_TRACE(s.why);
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, s.files);
        EXPECT_EQ(overrides(test::reference_edges(g)), s.before);
        auto saved = s.files;
        saved[s.path] = s.text;
        test::feed(g, s.path, s.text);
        g.settle();
        EXPECT_EQ(overrides(test::reference_edges(g)), s.after);
        EXPECT_EQ(test::reference_edges(g), edges_of(saved));
        test::feed(g, s.path, s.files.at(s.path));
        g.settle();
        EXPECT_EQ(test::reference_edges(g), edges_of(s.files)) << "and back";
    }
}

} // namespace
