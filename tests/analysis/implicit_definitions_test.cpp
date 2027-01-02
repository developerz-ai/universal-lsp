// What a program runs without writing its name: operators, conversions, destructors. Each is a
// definition, named one way however it is spaced, with what its body uses, and marked `implicit`.
#include "analysis/extract/vocabulary.hpp"
#include "cpp_targets.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Targets;
using test::targets_in;
namespace modifier = extract::modifier;

using Names = std::vector<std::string>;

/// `method Till::operator[]` of each definition that is run without its name, in file order.
Names implicit(const std::string& language, const std::string& source) {
    const auto f = test::extract(language, source);
    Names out;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if ((f.defs.modifiers[d] & modifier::implicit) != 0) {
            out.push_back(std::string(extract::to_string(f.defs.kind[d])) + " " +
                          std::string(f.str(f.defs.qualified_name[d])));
        }
    }
    return out;
}

/// `source` in a struct Till of the namespace shop.
Names of_till(const std::string& members) {
    auto out = implicit("cpp", "namespace shop {\nstruct Till {\n" + members + "\n};\n}\n");
    for (auto& name : out) {
        const std::string owner = "method shop::Till::";
        EXPECT_TRUE(name.starts_with(owner)) << name;
        name = name.substr(std::min(owner.size(), name.size()));
    }
    return out;
}

TEST(CppImplicitDefinitions, AnOperatorOrADestructorInItsClassIsAMethod) {
    EXPECT_EQ(of_till("~Till() { shut(); }"), Names{"~Till"});
    EXPECT_EQ(of_till("virtual ~Till() = default;"), Names{"~Till"});
    EXPECT_EQ(of_till("virtual ~Till() = 0;"), Names{"~Till"});
    EXPECT_EQ(of_till("~Till();"), Names{"~Till"});
    EXPECT_EQ(of_till("int operator[](int i) { return i; }"), Names{"operator[]"});
    EXPECT_EQ(of_till("int operator\n[] (int i) const;"), Names{"operator[]"});
    EXPECT_EQ(of_till("int operator()(int a, int b) const { return a; }"), Names{"operator()"});
    EXPECT_EQ(of_till("Till* operator->() { return this; }"), Names{"operator->"});
    EXPECT_EQ(of_till("Till& operator*() { return *this; }"), Names{"operator*"});
    EXPECT_EQ(of_till("Till& operator=(const Till&) = delete;"), Names{"operator="});
    EXPECT_EQ(of_till("Till& operator=(Till&&) noexcept = default;"), Names{"operator="});
    EXPECT_EQ(of_till("auto operator<=>(const Till&) const = default;"), Names{"operator<=>"});
    EXPECT_EQ(of_till("Till operator,(int) const;"), Names{"operator,"});
    EXPECT_EQ(of_till("void* operator new(unsigned long n);"), Names{"operator new"});
    EXPECT_EQ(of_till("void operator delete [] (void* p) noexcept;"), Names{"operator delete[]"});
    EXPECT_EQ(of_till("Till& operator++();\nTill operator++(int);"),
              (Names{"operator++", "operator++"}));
}

TEST(CppImplicitDefinitions, AConversionIsNamedByItsType) {
    EXPECT_EQ(of_till("explicit operator bool() const { return true; }"), Names{"operator bool"});
    EXPECT_EQ(of_till("operator unsigned  long() const;"), Names{"operator unsigned long"});
    EXPECT_EQ(of_till("operator const char *() const;"), Names{"operator const char*"});
    EXPECT_EQ(of_till("operator std::string&() &;"), Names{"operator std::string&"});
    EXPECT_EQ(of_till("operator bool /* open? */ () const;"), Names{"operator bool"});
    EXPECT_EQ(of_till("template <typename T> operator std::map<int,T>() const { return {}; }"),
              Names{"operator std::map<int, T>"});
    EXPECT_EQ(of_till("operator int() const = delete;"), Names{"operator int"});
}

TEST(CppImplicitDefinitions, SoIsOneOutsideItsClassAndAFreeOne) {
    EXPECT_EQ(implicit("cpp", "namespace shop {\n"
                              "int Till::operator[](int i) const { return i; }\n"
                              "Till::operator bool() const { return true; }\n"
                              "bool operator==(const Till& a, const Till& b) { return true; }\n"
                              "}\n"
                              "shop::Till::operator std::string() const { return {}; }\n"
                              "a::b::shop::Till::operator int() const { return 1; }\n"
                              "template <typename T> Box<T>::operator T() const { return {}; }\n"
                              "template <typename T> Box<T>::~Box() {}\n"
                              "long double operator \"\" _km(long double v) { return v; }\n"
                              "void* operator new(unsigned long n) { return nullptr; }\n"),
              (Names{"method shop::Till::operator[]", "method shop::Till::operator bool",
                     "function shop::operator==", "method shop::Till::operator std::string",
                     "method a::b::shop::Till::operator int", "method Box<T>::operator T",
                     "method Box<T>::~Box", "function operator\"\"_km", "function operator new"}));
}

/// As any other friend (CppNotFunctions.AFriendIsDeclaredElsewhere): declared here, it is the
/// function outside; with a body it is defined here, and no member.
TEST(CppImplicitDefinitions, AFriendIsNoMember) {
    EXPECT_EQ(implicit("cpp", "struct Till {\n  friend bool operator<(Till a, Till b);\n"
                              "  friend bool operator>(Till a, Till b) { return true; }\n};\n"),
              Names{"function Till::operator>"});
}

TEST(CppImplicitDefinitions, AMacroInFrontHidesNone) {
    EXPECT_EQ(implicit("cpp", "#define API __attribute__((used))\n"
                              "class API Till {\n public:\n"
                              "  API ~Till();\n"
                              "  API Till& operator+=(int n);\n"
                              "  API explicit operator bool() const { return true; }\n"
                              "  INLINE_API constexpr operator int() const { return 1; }\n"
                              "  API void open();\n};\n"),
              (Names{"method Till::~Till", "method Till::operator+=", "method Till::operator bool",
                     "method Till::operator int"}));
}

TEST(CppImplicitDefinitions, WhatIsNoneStaysNone) {
    EXPECT_EQ(implicit("cpp", "struct Till { void operatorHelper(); int operators; };\n"
                              "void run(Till* t) { t->~Till(); auto f = &Till::operator=; }\n"),
              Names{});
}

/// The grammar has no such statement, and reads a declaration: godot's LocalVector had a second
/// `operator=` in the first, and a `span` in that.
TEST(CppImplicitDefinitions, ACallAloneInAStatementIsNone) {
    const auto f = test::extract("cpp", "struct Till {\n"
                                        "  void operator=(const Till& o) { operator=(o.span()); }\n"
                                        "  void set(int o) { operator=(o); }\n};\n");
    Names all;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        all.emplace_back(f.str(f.defs.qualified_name[d]));
    }
    EXPECT_EQ(all, (Names{"Till", "Till::operator=", "Till::set"}));
}

/// `virtual` and `override` stand where any other method has them.
TEST(CppImplicitDefinitions, HasTheModifiersOfAMethod) {
    const auto f =
        test::extract("cpp", "struct Till : Base {\n  virtual operator bool() const;\n"
                             "  operator Row&() override;\n private:\n  ~Till() override;\n};\n");
    ASSERT_EQ(f.defs.size(), 4U);
    EXPECT_NE(f.defs.modifiers[1] & modifier::virtual_, 0U);
    EXPECT_NE(f.defs.modifiers[2] & modifier::override_, 0U);
    EXPECT_NE(f.defs.modifiers[3] & modifier::override_, 0U);
    EXPECT_EQ(f.defs.visibility[3], extract::Visibility::private_);
}

/// The definition of each declaration, by line.
Targets joined(const std::string& source) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", source}});
    const auto& r = g.resolver();
    const auto file = r.find("main.cpp");
    Targets out;
    if (!file) {
        ADD_FAILURE() << "main.cpp is not there";
        return out;
    }
    const auto& defs = r.surface(*file).defs;
    for (const auto& e : r.edges(*file)) {
        if (e.kind == graph::EdgeKind::defines && e.from_def != extract::kNone) {
            out.push_back(std::to_string(defs.name_range[e.to.def].start_line + 1) + "-" +
                          std::to_string(defs.name_range[e.from_def].start_line + 1));
        }
    }
    std::ranges::sort(out);
    return out;
}

/// The same where the type it makes has a path of its own, which is no path to an owner.
TEST(CppImplicitDefinitions, AConversionToAPathIsJoinedToo) {
    EXPECT_EQ(joined("namespace shop {\nstruct Till {\n"
                     "  operator std::string() const;\n"        // 3
                     "  operator ::shop::Row() const;\n};\n}\n" // 4
                     "namespace shop {\n"
                     "Till::operator std::string() const { return {}; }\n}\n"      // 8
                     "shop::Till::operator ::shop::Row() const { return {}; }\n"), // 10
              (Targets{"3-8", "4-10"}));
}

/// In a template and a class written out for one type, as any other member.
TEST(CppImplicitDefinitions, ASpecializationsAreJoinedAsOtherMembersAre) {
    const auto of = [](const std::string& before, const std::string& name) {
        const std::string member = "  " + before + name + "() const;\n};\n";
        const std::string body = name + "() const { return {}; }\n";
        return joined("template <class T> struct Box {\n" + member +
                      "template <> struct Box<int> {\n" + member + before + "Box<int>::" + body +
                      "template <class T> " + before + "Box<T>::" + body);
    };
    const auto ordinary = of("int ", "look");
    EXPECT_EQ(ordinary, Targets{"5-7"});
    EXPECT_EQ(of("", "operator std::string"), ordinary);
    EXPECT_EQ(of("int ", "operator<"), ordinary);
}

/// `operator==(3)` in a condition is a read of `operator` to the grammar, and no operator is
/// called that.
TEST(CppImplicitDefinitions, NoneIsCalledOperatorAlone) {
    EXPECT_EQ(targets_in("struct Till {\n  bool operator<(int) const;\n  void run();\n};\n"
                         "bool Till::operator<(int) const { return true; }\n"
                         "void Till::run() { if (operator==(3)) { return; } }\n",
                         "main.cpp:Till::run"),
              Targets{"main.cpp:1"});
}

/// What the body uses is the operator's, not the class's around it.
TEST(CppImplicitDefinitions, OwnsWhatItsBodyUses) {
    const std::string source = "int look();\nint shut();\nstruct Till {\n"
                               "  ~Till() { shut(); }\n"
                               "  int operator[](int i) { return look(); }\n"
                               "  operator int() const { return look(); }\n};\n";
    EXPECT_EQ(targets_in(source, "main.cpp:Till"), Targets{});
    EXPECT_EQ(targets_in(source, "main.cpp:Till::~Till"), Targets{"main.cpp:2"});
    EXPECT_EQ(targets_in(source, "main.cpp:Till::operator[]"), Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in(source, "main.cpp:Till::operator int"), Targets{"main.cpp:1"});
}

/// docs/analysis/known-limits.md, "What has no edge".
TEST(CppImplicitDefinitions, PinnedNoUseOfOneHasAnEdge) {
    EXPECT_EQ(targets_in("struct Till {\n  ~Till() {}\n  int operator[](int i) { return i; }\n"
                         "  explicit operator bool() const { return true; }\n};\n"
                         "void run(Till& t, Till* p) {\n  t[1];\n  if (t) { p->~Till(); }\n"
                         "  p->Till::operator[](1);\n}\n"),
              Targets{"main.cpp:1"})
        << "the class alone";
}

/// Outside its class too it sees the class's members: its owner is what stands in front of its
/// name, and not of the `::` in the type it converts to.
TEST(CppImplicitDefinitions, SeesTheMembersOfItsClassFromOutside) {
    const std::string source = "struct Till {\n  int look() const;\n"
                               "  operator std::string() const;\n"
                               "  bool operator<(int) const;\n"
                               "  int operator->*(int) const;\n};\n"
                               "int look();\n"
                               "Till::operator std::string() const { return look(); }\n"
                               "bool Till::operator<(int) const { return look(); }\n"
                               "int Till::operator->*(int) const { return look(); }\n";
    for (const std::string name : {"operator std::string", "operator<", "operator->*"}) {
        EXPECT_EQ(targets_in(source, "main.cpp:Till::" + name),
                  (Targets{"main.cpp:1", "main.cpp:2"}))
            << name;
    }
}

TEST(CppImplicitDefinitions, KnowsWhatThisIsFromOutside) {
    const std::string source = "struct Other {\n  int look() const;\n};\n"
                               "struct Till {\n  int look() const;\n"
                               "  operator shop::Row() const;\n  int operator->*(int) const;\n};\n"
                               "Till::operator shop::Row() const { return this->look(); }\n"
                               "int Till::operator->*(int) const { return this->look(); }\n";
    for (const std::string name : {"operator shop::Row", "operator->*"}) {
        EXPECT_EQ(targets_in(source, "main.cpp:Till::" + name),
                  (Targets{"main.cpp:4", "main.cpp:5"}))
            << name;
    }
}

TEST(CppImplicitDefinitions, ADeclarationAndItsDefinitionAreOne) {
    EXPECT_EQ(joined("struct Till {\n"
                     "  ~Till();\n"                          // 2
                     "  int operator [] (int i) const;\n"    // 3
                     "  int operator[](int i);\n"            // 4
                     "  bool operator==(int) const;\n"       // 5
                     "  bool operator==(long) const;\n"      // 6
                     "  operator const char *() const;\n"    // 7
                     "  operator bool() const;\n"            // 8
                     "  template <class T> operator T*();\n" // 9
                     "};\n"
                     "Till::~Till() {}\n"                                 // 11
                     "int Till::operator[](int i) const { return i; }\n"  // 12
                     "bool Till::operator==(long) const { return 1; }\n"  // 13
                     "Till::operator const char*() const { return 0; }\n" // 14
                     "template <class T> Till::operator T*() { return 0; }\n"
                     "bool operator==(Till, int);\n"                    // 16
                     "bool operator ==(Till, int) { return true; }\n"), // 17
              (Targets{"16-17", "2-11", "3-12", "6-13", "7-14", "9-15"}));
}

/// A conversion is called what it makes, and uses that.
TEST(ImplicitDefinitions, AConversionUsesItsType) {
    EXPECT_EQ(
        test::targets({{"a.cs", "class Row { }\nclass Till {\n"
                                "  public static explicit operator Row(Till t) => null;\n}\n"}},
                      "a.cs:Till.operator Row"),
        (Targets{"a.cs:1", "a.cs:2"}));
    EXPECT_EQ(targets_in("struct Row {};\nstruct Till {\n  operator Row*() const;\n};\n",
                         "main.cpp:Till::operator Row*"),
              Targets{"main.cpp:1"});
}

TEST(ImplicitDefinitions, OfTheOtherLanguages) {
    EXPECT_EQ(implicit("csharp", "class Till {\n  int this[int i] { get { return i; } }\n"
                                 "  public static Till operator +(Till a, Till b) => a;\n"
                                 "  public static explicit operator bool(Till a) => true;\n"
                                 "  public static implicit operator Shop.Row(Till a) => null;\n"
                                 "  ~Till() { Shut(); }\n  void Shut() {}\n}\n"),
              (Names{"method Till.this", "method Till.+", "method Till.operator bool",
                     "method Till.operator Shop.Row", "method Till.~Till"}));
    EXPECT_EQ(implicit("dart", "abstract class Till {\n  int operator [](int i) => i;\n"
                               "  void operator []=(int i, int v) {}\n"
                               "  bool operator ==(Object other);\n  Till operator -() => this;\n"
                               "  int operator ~() => 1;\n  void open() {}\n}\n"),
              (Names{"method Till.[]", "method Till.[]=", "method Till.==", "method Till.-",
                     "method Till.~"}));
    EXPECT_EQ(implicit("swift",
                       "class Till {\n  static func == (a: Till, b: Till) -> Bool { true }\n"
                       "  static prefix func - (a: Till) -> Till { a }\n"
                       "  subscript(i: Int) -> Int { i }\n  deinit { }\n"
                       "  func open() {}\n}\n"
                       "extension Till { static func < (a: Till, b: Till) -> Bool { true } }\n"
                       "protocol Same { static func ~= (a: Self, b: Self) -> Bool }\n"
                       "func +++ (a: Till, b: Till) -> Till { a }\n"),
              (Names{"method Till.==", "method Till.-", "method Till.subscript",
                     "method Till.deinit", "method Till.<", "method Same.~=", "function +++"}));
    // A dot, or a sign that is no ASCII: `计` begins a name.
    EXPECT_EQ(implicit("swift",
                       "struct Till {\n  static func .+ (a: Till, b: Till) -> Till { a }\n"
                       "  static prefix func √ (a: Till) -> Till { a }\n"
                       "  func 计() {}\n  func open() {}\n}\n"
                       "enum Kind { static func .== (a: Kind, b: Kind) -> Bool { true } }\n"
                       "extension Till { static func .&= (a: inout Till, b: Till) {} }\n"
                       "protocol Same { static func ∘ (a: Self, b: Self) -> Self }\n"
                       "func ...< (a: Till, b: Till) -> Till { a }\n"),
              (Names{"method Till..+", "method Till.√",
                     "method Kind..==", "method Till..&=", "method Same.∘", "function ...<"}));
    // The grammar knows the two of a range as nothing else (docs/analysis/known-limits.md).
    EXPECT_EQ(implicit("swift", "func ... (a: Till, b: Till) -> Till { a }\n"
                                "func ..< (a: Till, b: Till) -> Till { a }\n"),
              Names{});
    EXPECT_EQ(
        implicit("scala", "class Till {\n  def +(o: Till): Till = o\n  def ::(i: Int): Till\n"
                          "  def apply(i: Int): Int = i\n  def unary_- : Till = this\n"
                          "  def open(): Unit = {}\n}\n"),
        (Names{"method Till.+", "method Till.::", "method Till.apply", "method Till.unary_-"}));
    EXPECT_EQ(implicit("kotlin", "class Till {\n  operator fun get(i: Int): Int = i\n"
                                 "  private inline operator fun plus(o: Till) = o\n"
                                 "  fun open() {}\n}\noperator fun Till.minus(o: Till) = o\n"),
              (Names{"method Till.get", "method Till.plus", "function Till.minus"}));
    EXPECT_EQ(implicit("ruby", "class Till\n  def [](i)\n  end\n  def ==(o)\n  end\n"
                               "  def -@\n  end\n  def self.[](i)\n  end\n  def method_missing(n)\n"
                               "  end\n  def open\n  end\nend\n"),
              (Names{"method Till::[]", "method Till::==", "method Till::-@", "method Till::[]",
                     "method Till::method_missing"}));
    EXPECT_EQ(implicit("python", "class Till:\n    def __init__(self):\n        pass\n"
                                 "    def __getitem__(self, i):\n        return i\n"
                                 "    def __private(self):\n        pass\n"),
              Names{"method Till.__getitem__"});
    EXPECT_EQ(implicit("php", "<?php\nclass Till {\n  function __construct() {}\n"
                              "  function __destruct() {}\n  function __get($n) {}\n"
                              "  function open() {}\n}\n"),
              (Names{"method Till::__destruct", "method Till::__get"}));
    EXPECT_EQ(implicit("lua", "local Till = {}\nfunction Till:__add(o) end\n"
                              "Till.__call = function() end\nfunction Till:open() end\n"
                              "return setmetatable({}, { __index = function() end })\n"),
              (Names{"method Till.__add", "function Till.__call", "method __index"}));
    EXPECT_EQ(implicit("typescript", "class Till {\n  toString() { return '' }\n  open() {}\n}\n"),
              Names{"method Till.toString"});
    EXPECT_EQ(implicit("haskell", "module A where\n(<+>) :: Int -> Int -> Int\na <+> b = a\n"
                                  "(|>) a f = f a\nopen = 1\n"),
              (Names{"function <+>", "function |>"}));
    EXPECT_EQ(implicit("elixir",
                       "defmodule Till do\n  def a <~> b, do: a\n"
                       "  defp a +++ b when is_list(a) do\n    a\n  end\n"
                       "  defmacro a ~> b, do: a\n  def open(x \\\\ 1), do: x + 1\nend\n"),
              (Names{"function Till.<~>", "function Till.+++", "macro Till.~>"}));
    // `gcd` too: Base's own code may call it, and by another name it is no method of Base's.
    EXPECT_EQ(implicit("julia", "module Shop\nBase.getindex(t, i) = i\nBase.:+(a, b) = a\n"
                                "Base.gcd(a, b) = a\nOther.open(t) = 1\nend\n"),
              (Names{"function Shop.getindex", "function Shop.+", "function Shop.gcd"}));
}

/// All of the top level is one node of the grammar: an operator is its own equation, and holds
/// nothing of what follows it.
TEST(ImplicitDefinitions, HaskellsOperatorEndsWhereItsEquationDoes) {
    const auto f = test::extract("haskell", "module A where\na <+> b = a\nlook x = x\n"
                                            "(|>) a f = f a\n(<|) = look\nshut x = x\n"
                                            "class Same t where\n  (<=>) :: t -> t -> t\n"
                                            "  same :: t -> t\n"
                                            "instance Same Int where\n  a <=> b = a\n"
                                            "  same x = x\n");
    Names out;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        const auto parent = f.defs.parent[d];
        const auto& range = f.defs.range[d];
        out.push_back(
            (parent == extract::kNone ? "" : std::string(f.str(f.defs.name[parent])) + ">") +
            std::string(f.str(f.defs.name[d])) + " " + std::to_string(range.start_line + 1) + "-" +
            std::to_string(range.end_line + 1));
    }
    EXPECT_EQ(out, (Names{"A 1-1", "<+> 2-2", "look 3-3", "|> 4-4", "<| 5-5", "shut 6-6",
                          "Same 7-9", "Same><=> 8-8", "Same>same 9-9", "<=> 11-11", "same 12-12"}));
}

/// What a language starts a program with, or runs when a file is loaded and an object goes: by that
/// name alone, and only where it means that one.
TEST(ImplicitDefinitions, WhatTheLanguageStartsByItsName) {
    EXPECT_EQ(implicit("c", "int main(void) { return 0; }\nint start(void) { return 0; }\n"),
              Names{"function main"});
    EXPECT_EQ(implicit("cpp",
                       "int main() { return 0; }\nnamespace app { int main() { return 1; } }\n"
                       "struct Till { int main() { return 2; } };\n"),
              Names{"function main"});
    EXPECT_EQ(implicit("objc", "int main(int c, char **v) { return 0; }\n@implementation Till\n"
                               "- (void)dealloc { }\n+ (void)load { }\n- (void)load { }\n@end\n"),
              (Names{"function main", "method Till.dealloc", "method Till.load"}));
    EXPECT_EQ(implicit("go", "package main\n\nfunc main() {}\nfunc init() {}\n\ntype Till int\n\n"
                             "func (t Till) init() {}\n"),
              (Names{"function main", "function init"}));
    EXPECT_EQ(implicit("go", "package shop\n\nfunc main() {}\n"), Names{});
    EXPECT_EQ(implicit("rust", "fn main() {}\nmod till { fn main() {} }\n"),
              Names{"function main"});
    EXPECT_EQ(implicit("rust", "async fn main() {}\n"), Names{"function main"});
    EXPECT_EQ(implicit("java", "class Till {\n  public static void main(String[] args) {}\n"
                               "  static void main(int n) {}\n}\n"
                               "class Desk { static void main(String... args) {} }\n"
                               "class Door { void main() {} }\n"),
              (Names{"method Till.main", "method Desk.main", "method Door.main"}));
    EXPECT_EQ(implicit("kotlin", "suspend fun main() {}\nclass Till { fun main() {} }\n"
                                 "object Desk { @JvmStatic fun main(args: Array<String>) {} }\n"),
              (Names{"function main", "method Desk.main"}));
    EXPECT_EQ(implicit("scala", "object Till {\n  def main(args: Array[String]): Unit = {}\n}\n"
                                "class Desk {\n  def main(n: Int): Int = n\n}\n"),
              Names{"method Till.main"});
    EXPECT_EQ(implicit("dart", "void main() {}\nclass Till { void main() {} }\n"),
              Names{"function main"});
    EXPECT_EQ(implicit("swift", "@main\nstruct App {\n  static func main() {}\n}\n"
                                "struct Till { static func main() {} }\nfunc main() {}\n"),
              Names{"method App.main"});
    EXPECT_EQ(implicit("csharp", "class Till {\n  static void Main(string[] args) { }\n}\n"
                                 "class Desk { void Main() { } }\n"),
              Names{"method Till.Main"});
    EXPECT_EQ(implicit("zig", "pub fn main() void {}\n"
                              "const Till = struct {\n    pub fn main() void {}\n};\n"),
              Names{"function main"});
    EXPECT_EQ(implicit("elm", "module Main exposing (main)\nmain = 1\nother = 2\n"),
              Names{"constant main"});
}

TEST(ImplicitDefinitions, HaskellsMainIsOfTheModuleMain) {
    EXPECT_EQ(implicit("haskell", "module Main where\nmain = return ()\n"), Names{"constant main"});
    EXPECT_EQ(implicit("haskell", "import Data.List\nmain = return ()\n"), Names{"constant main"});
    EXPECT_EQ(implicit("haskell", "module Till (main) where\nimport Data.List\nmain = return ()\n"),
              Names{});
}

TEST(ImplicitDefinitions, WhatALanguageRunsOfAModuleAndAScript) {
    EXPECT_EQ(
        implicit("perl", "package Till;\nsub import { }\nsub DESTROY { }\nsub open { }\n1;\n"),
        (Names{"function import", "function DESTROY"}));
    EXPECT_EQ(implicit("elixir", "defmodule Till do\n  defmacro __using__(opts), do: opts\n"
                                 "  defmacro open(x), do: x\nend\n"),
              Names{"macro Till.__using__"});
    EXPECT_EQ(implicit("julia", "module Till\nfunction __init__()\n  1\nend\nend\n"),
              Names{"function Till.__init__"});
    EXPECT_EQ(implicit("gdscript", "func _init():\n\tpass\nfunc open():\n\tpass\n"),
              Names{"method _init"});
}

/// `Hashable` is a type's that names it, here or in an extension: without its own `hash(into:)` the
/// compiler writes one, and says nothing.
TEST(ImplicitDefinitions, WhatSwiftsLibraryCallsByItsName) {
    const std::string body =
        " {\n  var debugDescription: String { \"\" }\n"
        "  func hash(into h: inout Hasher) {}\n"
        "  func encode(to encoder: any Encoder) throws {}\n  func open() {}\n}\n";
    const Names called{"method Till.hash", "method Till.encode"};
    EXPECT_EQ(implicit("swift", "struct Till: Hashable" + body), called);
    EXPECT_EQ(implicit("swift", "extension Till: Swift.Codable" + body), called);
    EXPECT_EQ(implicit("swift", "class Till: Box, CustomDebugStringConvertible" + body),
              Names{"field Till.debugDescription"});
    EXPECT_EQ(implicit("swift", "enum Till: Error, LocalizedError {\n  case shut\n"
                                "  var errorDescription: String? { nil }\n}\n"),
              Names{"field Till.errorDescription"});
    EXPECT_EQ(implicit("swift", "struct Till" + body), Names{});
    EXPECT_EQ(implicit("swift", "struct Till: Hashable {\n  func hash(of n: Int) {}\n"
                                "  func encode(to rows: Rows) {}\n}\n"),
              Names{});
}

/// Godot calls a method of a node by its name, and what every object has. In a script that is built
/// on no node `_process` is a name like any other.
TEST(ImplicitDefinitions, WhatGodotCallsByItsName) {
    const std::string body = "func _process(delta):\n\tpass\nfunc _to_string():\n\treturn ''\n"
                             "func _helper():\n\tpass\nstatic func _input(x):\n\tpass\n";
    const Names both{"function _process", "function _to_string"};
    EXPECT_EQ(implicit("gdscript", "extends Node\n" + body), both);
    EXPECT_EQ(implicit("gdscript", "@tool\nclass_name Till extends Control\n" + body), both);
    EXPECT_EQ(implicit("gdscript", "class_name Till\nextends \"res://base.gd\"\n" + body), both);
    EXPECT_EQ(implicit("gdscript", "class_name Till\n" + body), Names{"function _to_string"});
    EXPECT_EQ(implicit("gdscript", "extends Resource\n" + body), Names{"function _to_string"});
    EXPECT_EQ(implicit("gdscript",
                       "extends Resource\nclass In extends Node2D:\n\tfunc _draw():\n\t\tpass\n"
                       "class Out:\n\tfunc _draw():\n\t\tpass\n"
                       "static func _static_init():\n\tpass\n"),
              (Names{"method In._draw", "function _static_init"}));
}

} // namespace
