// A rename to a name that means something else there by nothing that the scopes of the text
// declare: a member of a base of the class around, what another place that opens the namespace has,
// a name of the language or of a library, which only its uses tell of. None of it is an error to a
// compiler.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

struct TakenFar {
    std::string test;
    std::string handle;
    std::string now;
    std::map<std::string, std::string> files;
    std::vector<std::string> told;     // what stops it: `path:line  code`, by path
    std::vector<std::string> beside{}; // what may stand beside it, and stops nothing
};

std::ostream& operator<<(std::ostream& out, const TakenFar& c) {
    return out << c.test;
}

/// Of a type around the use, or of another place that opens its namespace.
const std::vector<TakenFar>& of_a_scope() {
    static const std::vector<TakenFar> kCases{
        {"BaseOfAnInnerClassJava",
         "A.java:Outer.load",
         "fetch",
         {{"A.java", "class P {\n    int fetch() { return 7; }\n}\n\nclass Outer {\n"
                     "    int load() { return 1; }\n    class In extends P {\n"
                     "        int go() { return load(); }\n    }\n}\n"}},
         {"A.java:2  method P.fetch"}},
        {"BaseBehindAStaticImportJava",
         "u/Util.java:Util.load",
         "fetch",
         {{"u/Util.java",
           "package u;\npublic class Util {\n    public static int load() { return 1; }\n}\n"},
          {"P.java", "class P {\n    int fetch() { return 7; }\n}\n"},
          {"A.java", "import static u.Util.load;\n\nclass A extends P {\n"
                     "    int go() { return load(); }\n}\n"}},
         {"P.java:2  method P.fetch"}},
        {"TypeThatAClassInheritsJava",
         "A.java:Outer.Till",
         "Desk",
         {{"A.java", "class Outer {\n    static class Till {\n    }\n}\n\nclass Desk {\n}\n\n"
                     "class Sub extends Outer {\n    Object go() { return new Desk(); }\n}\n"}},
         {"A.java:6  class Desk {"}},
        {"BaseOfTheClassAroundCpp",
         "a.cpp:load",
         "fetch",
         {{"a.cpp", "int load() { return 1; }\nstruct P {\n  int fetch() { return 7; }\n};\n"
                    "struct In : P {\n  int go() { return load(); }\n};\n"}},
         {"a.cpp:3  method P::fetch"}},
        {"BaseOfTheClassAroundKotlin",
         "a.kt:load",
         "fetch",
         {{"a.kt", "fun load() = 1\n\nopen class P {\n    fun fetch() = 7\n}\n\n"
                   "class In : P() {\n    fun go() = load()\n}\n"}},
         {"a.kt:4  method P.fetch"}},
        {"FunctionThatASubclassCallsKotlin",
         "a.kt:P.load",
         "fetch",
         {{"a.kt", "fun fetch() = 1\n\nopen class P {\n    fun load() = 7\n}\n\n"
                   "class In : P() {\n    fun go() = fetch()\n}\n"}},
         {"a.kt:1  fun fetch() = 1"}},
        {"NamespaceOpenedAgainCpp",
         "a.cpp:load",
         "fetch",
         {{"a.cpp", "int load() { return 1; }\nnamespace shop {\nint fetch() { return 7; }\n}\n"
                    "namespace shop {\nint go() { return load(); }\n}\n"}},
         {"a.cpp:3  function shop::fetch"}},
        {"NamespaceOpenedAgainTypeScript",
         "a.ts:load",
         "fetch",
         {{"a.ts", "function load() { return 1; }\nnamespace Shop {\n"
                   "  export function fetch() { return 7; }\n}\nnamespace Shop {\n"
                   "  export function go() { return load(); }\n}\n"}},
         {"a.ts:3  function Shop.fetch"}},
        {"ModuleOpenedAgainRuby",
         "a.rb:Till",
         "Desk",
         {{"a.rb", "class Till\n  def n = 1\nend\n\nmodule Shop\n  class Desk\n    def n = 2\n"
                   "  end\nend\n\nmodule Shop\n  def self.go = Till.new.n\nend\n"}},
         {"a.rb:6  class Shop::Desk"}},
        {"ClassMadePublicPython",
         "a.py:A.__secret",
         "hidden",
         {{"a.py", "class A:\n    def __secret(self):\n        return 1\n\n"
                   "    def go(self):\n        return self.__secret()\n\n\n"
                   "class B(A):\n    def hidden(self):\n        return 2\n"}},
         {"a.py:10  method B.hidden, which would override this one"}},
        {"PrivateNameOfClassesWithoutALetterPython", // which mangle none
         "a.py:___.load",
         "__fetch",
         {{"a.py", "class ___:\n    def load(self):\n        return 1\n\n\n"
                   "class ____(___):\n    def __fetch(self):\n        return 2\n"}},
         {"a.py:7  method ____.__fetch, which would override this one"}},
        // The file that uses it writes the new name nowhere.
        {"NamespaceOpenedInAHeaderCpp",
         "a.cpp:load",
         "fetch",
         {{"shop.hpp", "namespace shop {\nint fetch();\n}\n"},
          {"a.cpp", "#include \"shop.hpp\"\nint load() { return 1; }\n"
                    "namespace shop {\nint go() { return load(); }\n}\n"}},
         {"shop.hpp:2  function shop::fetch"}},
        {"ModuleOpenedInAnotherFileRuby",
         "till.rb:Till",
         "Desk",
         {{"till.rb", "class Till\n  def n = 1\nend\n"},
          {"desk.rb", "module Shop\n  class Desk\n    def n = 2\n  end\nend\n"},
          {"go.rb", "module Shop\n  def self.go = Till.new.n\nend\n"}},
         {"desk.rb:2  class Shop::Desk"}},
        {"PackageThatIsNearerThanAStarJava",
         "u/Till.java:Till",
         "Desk",
         {{"u/Till.java", "package u;\n\npublic class Till {\n}\n"},
          {"a/Desk.java", "package a;\n\nclass Desk {\n}\n"},
          {"a/A.java", "package a;\n\nimport u.*;\n\nclass A {\n"
                       "    Object go() { return new Till(); }\n}\n"}},
         {"a/Desk.java:3  class Desk"}},
        {"PackageThatIsNearerThanAStarKotlin",
         "u/a.kt:load",
         "fetch",
         {{"u/a.kt", "package u\n\nfun load() = 1\n"},
          {"a/own.kt", "package a\n\nfun fetch() = 7\n"},
          {"a/b.kt", "package a\n\nimport u.*\n\nfun go() = load()\n"}},
         {"a/own.kt:3  function fetch"}},
        // Counter-examples.
        {"PackageWhoseOwnIsMeantJava",
         "u/Till.java:Till",
         "Desk",
         {{"u/Till.java", "package u;\n\npublic class Till {\n}\n"},
          {"a/Desk.java", "package a;\n\nclass Desk {\n}\n"},
          {"a/A.java", "package a;\n\nimport u.*;\n\nclass A {\n"
                       "    Object go() { return new Desk(); }\n}\n"}},
         {}},
        {"PackageThatKeepsItToAFileKotlin",
         "u/a.kt:load",
         "fetch",
         {{"u/a.kt", "package u\n\nfun load() = 1\n"},
          {"a/own.kt", "package a\n\nprivate fun fetch() = 7\n"},
          {"a/b.kt", "package a\n\nimport u.*\n\nfun go() = load()\n"}},
         {}},
        {"PackageBesideAnImportByNameJava",
         "u/Till.java:Till",
         "Desk",
         {{"u/Till.java", "package u;\n\npublic class Till {\n}\n"},
          {"a/Desk.java", "package a;\n\nclass Desk {\n}\n"},
          {"a/A.java", "package a;\n\nimport u.Till;\n\nclass A {\n"
                       "    Object go() { return new Till(); }\n}\n"}},
         {}},
        {"NamespaceOfAnotherNameCpp",
         "a.cpp:load",
         "fetch",
         {{"a.cpp", "int load() { return 1; }\nnamespace bank {\nint fetch() { return 7; }\n}\n"
                    "namespace shop {\nint go() { return load(); }\n}\n"}},
         {}},
        {"FunctionThatTheNamespaceKeepsTypeScript",
         "a.ts:load",
         "fetch",
         {{"a.ts", "function load() { return 1; }\nnamespace Shop {\n"
                   "  function fetch() { return 7; }\n}\nnamespace Shop {\n"
                   "  export function go() { return load(); }\n}\n"}},
         {}},
        {"PrivateMethodOfTheBaseJava",
         "A.java:Outer.load",
         "fetch",
         {{"A.java", "class P {\n    private int fetch() { return 7; }\n}\n\nclass Outer {\n"
                     "    int load() { return 1; }\n    class In extends P {\n"
                     "        int go() { return load(); }\n    }\n}\n"}},
         {}},
        {"BaseOfAClassThatDoesNotUseItKotlin",
         "a.kt:load",
         "fetch",
         {{"a.kt", "fun load() = 1\n\nopen class P {\n    fun fetch() = 7\n}\n\n"
                   "class In : P()\n\nfun go() = load()\n"}},
         {}},
    };
    return kCases;
}

/// Of the language or a library: a use says it, and no definition.
const std::vector<TakenFar>& of_a_library() {
    static const std::vector<TakenFar> kCases{
        {"OtherFileOfThePackageGo",
         "till/a.go:load",
         "len",
         {{"till/a.go", "package till\n\nfunc load(x []int) int { return 1 }\n"},
          {"till/b.go", "package till\n\nfunc use(x []int) int { return len(x) }\n"}},
         {"till/b.go:3  func use(x []int) int { return len(x) }"}},
        {"PackageThatIsImportedGo",
         "till/a.go:load",
         "fmt",
         {{"till/a.go", "package till\n\nimport \"fmt\"\n\nfunc load() int { return 1 }\n\n"
                        "func use() { fmt.Println(load()) }\n"}},
         {"till/a.go:7  func use() { fmt.Println(load()) }"}},
        {"ClassOfTheLanguageJava",
         "Till.java:Till",
         "Integer",
         {{"Till.java", "class Till {\n}\n"},
          {"A.java", "class A {\n    int go() { return Integer.parseInt(\"3\"); }\n}\n"}},
         {"A.java:2  int go() { return Integer.parseInt(\"3\"); }"}},
        {"MethodOfEverybodyRuby",
         "a.rb:load_all",
         "puts",
         {{"a.rb", "def load_all(x)\n  x\nend\n\nputs 2\n"}},
         {"a.rb:5  puts 2"}},
        {"OtherFileOfThePackageKotlin",
         "a.kt:load",
         "maxOf",
         {{"a.kt", "fun load(a: Int, b: Int) = 1\n"}, {"b.kt", "fun go() = maxOf(1, 2)\n"}},
         {"b.kt:1  fun go() = maxOf(1, 2)"}},
        {"WhoImportsItKotlin",
         "shop/a.kt:load",
         "maxOf",
         {{"shop/a.kt", "package shop\n\nfun load(a: Int, b: Int) = 1\n"},
          {"desk/b.kt", "package desk\n\nimport shop.load\n\nfun go() = maxOf(1, load(1, 2))\n"}},
         {"desk/b.kt:5  fun go() = maxOf(1, load(1, 2))"}},
        {"GlobRust",
         "src/lib.rs:load",
         "max",
         {{"Cargo.toml", "[package]\nname = \"till\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "use std::cmp::*;\n\nfn load(a: i32) -> i32 { a }\n\n"
                         "pub fn go() -> i32 { load(1) + max(1, 2) }\n"}},
         {"src/lib.rs:5  pub fn go() -> i32 { load(1) + max(1, 2) }"}},
        {"KernelElixir",
         "a.ex:Till.load",
         "length",
         {{"a.ex", "defmodule Till do\n  def load(x), do: map_size(x)\n"
                   "  def go(n), do: load(n) + length([1])\nend\n"}},
         {"a.ex:3  def go(n), do: load(n) + length([1])"}},
        {"WhoTakesTheHeaderC",
         "till.c:load",
         "abs",
         {{"till.h", "int load(int a);\n"},
          {"till.c", "#include \"till.h\"\nint load(int a) { return a; }\n"},
          {"use.c", "#include \"till.h\"\nint go(int a) { return abs(a); }\n"}},
         {"use.c:2  int go(int a) { return abs(a); }"}},
        {"FunctionThatTakesItByDefaultElixir",
         "a.ex:Till.load",
         "length",
         {{"a.ex", "defmodule Till do\n  def load(x, y \\\\ 1), do: x + y\n"
                   "  def go(n), do: load(n, 1) + length([1])\nend\n"}},
         {"a.ex:3  def go(n), do: load(n, 1) + length([1])"}},
        {"DefaultThatMakesTheOtherElixir",
         "a.ex:Till.load",
         "fetch",
         {{"a.ex", "defmodule Till do\n  def load(x, y \\\\ 1), do: x + y\n"
                   "  def fetch(x), do: x\n  def go(n), do: load(n, 1)\nend\n"}},
         {"a.ex:3  def fetch(x), do: x"}},
        {"NamespaceHidesWhateverItTakesCpp",
         "a.cpp:shop::load",
         "abs",
         {{"a.cpp",
           "#include <cstdlib>\nnamespace shop {\nint load(int a, int b) { return a + b; }\n"
           "int go(int a) { return abs(a); }\n}\n"}},
         {"a.cpp:4  int go(int a) { return abs(a); }"}},
        // It may be a member of what is not here.
        {"ClassWithABaseFromOutsideKotlin",
         "a.kt:load",
         "fetch",
         {{"a.kt", "fun load() = 1\n"},
          {"b.kt", "import org.desk.Base\n\nclass Low : Base() {\n    fun go() = fetch()\n}\n"}},
         {},
         {"b.kt:4  fun go() = fetch()"}},
        {"BlockThatRunsOnAnObjectKotlin",
         "a.kt:load",
         "append",
         {{"a.kt", "fun load(x: String) = 1\n"},
          {"b.kt", "fun go(all: StringBuilder) = with(all) { append(\"x\") }\n"}},
         {},
         {"b.kt:1  fun go(all: StringBuilder) = with(all) { append(\"x\") }"}},
        // Counter-examples.
        {"FileOfAnotherPackageGo",
         "till/a.go:load",
         "len",
         {{"till/a.go", "package till\n\nfunc load(x []int) int { return 1 }\n"},
          {"bank/b.go", "package bank\n\nfunc use(x []int) int { return len(x) }\n"}},
         {}},
        {"FunctionThatTakesAnotherNumberElixir",
         "a.ex:Till.load",
         "length",
         {{"a.ex", "defmodule Till do\n  def load(x, y), do: x + y\n"
                   "  def go(n), do: load(n, 1) + length([1])\nend\n"}},
         {}},
        {"FunctionThatTakesAnotherNumberErlang",
         "till.erl:load",
         "length",
         {{"till.erl", "-module(till).\n-export([go/1]).\n\nload(X, Y) -> X + Y.\n\n"
                       "go(N) -> load(N, 1) + length([1]).\n"}},
         {}},
        {"FunctionThatTakesAnotherNumberKotlin",
         "a.kt:load",
         "maxOf",
         {{"a.kt", "fun load(a: Int) = a\n"}, {"b.kt", "fun go() = maxOf(1, 2)\n"}},
         {}},
        {"FunctionThatTakesAnotherNumberCpp",
         "a.cpp:load",
         "abs",
         {{"a.cpp", "#include <cstdlib>\nint load(int a, int b) { return a + b; }\n"
                    "int go(int a) { return abs(a); }\n"}},
         {}},
        {"MethodOfAValueJava",
         "Till.java:Till.load",
         "get",
         {{"Till.java", "import java.util.List;\n\nclass Till {\n    int load() { return 1; }\n"
                        "    Object go(List<Object> all) { return all.get(load()); }\n}\n"}},
         {}},
        {"VariableOfTheNameGo",
         "till/a.go:load",
         "err",
         {{"till/a.go", "package till\n\nfunc load() int { return 1 }\n"},
          {"till/b.go", "package till\n\nfunc use(f func() error) error {\n\terr := f()\n"
                        "\treturn err\n}\n"}},
         {}},
    };
    return kCases;
}

/// Beside what always wins: a member an extension, a type parameter a type.
const std::vector<TakenFar>& of_what_wins() {
    static const std::vector<TakenFar> kCases{
        {"ExtensionOntoAMemberKotlin",
         "a.kt:load",
         "fetch",
         {{"a.kt", "class P {\n    fun fetch() = 7\n}\n\nfun P.load() = 1\n"}},
         {"a.kt:2  method P.fetch"}},
        {"MemberOntoAnExtensionKotlin",
         "a.kt:P.load",
         "fetch",
         {{"a.kt", "class P {\n    fun load() = 7\n}\n\nfun P.fetch() = 1\n"}},
         {"a.kt:5  function P.fetch"}},
        {"ExtensionOntoAMemberCSharp",
         "A.cs:Ext.Load",
         "Fetch",
         {{"A.cs", "class P {\n    public int Fetch() => 7;\n}\n\nstatic class Ext {\n"
                   "    public static int Load(this P p) => 1;\n}\n"}},
         {"A.cs:2  method P.Fetch"}},
        {"ExtensionThatTakesMoreKotlin",
         "a.kt:load",
         "fetch",
         {{"a.kt", "class P {\n    fun fetch() = 7\n}\n\nfun P.load(by: Int) = by\n"}},
         {},
         {"a.kt:2  method P.fetch"}},
        {"ExtensionOfAnotherTypeKotlin",
         "a.kt:load",
         "fetch",
         {{"a.kt", "class P {\n    fun fetch() = 7\n}\n\nclass Q\n\nfun Q.load() = 1\n"}},
         {}},
        // No subclass has it, so what one calls there stays what it is.
        {"PrivateMethodAboveJava",
         "Till.java:Till.load",
         "fetch",
         {{"Till.java", "class Till {\n    private int load() { return 1; }\n}\n"},
          {"Low.java", "import static u.Util.fetch;\n\nclass Low extends Till {\n"
                       "    int go() { return fetch(); }\n}\n"}},
         {}},
        {"TypeParameterTypeScript",
         "a.ts:Till",
         "T",
         {{"a.ts", "interface Till {\n  n: number;\n}\nclass Box<T> {\n  t?: T;\n"
                   "  put(i: Till) {\n    return i.n;\n  }\n}\n"}},
         {"a.ts:4  class Box<T> {"}},
        {"TypeParameterJava",
         "Till.java:Till",
         "T",
         {{"Till.java", "class Till {\n}\n"},
          {"Box.java", "class Box<T> {\n    void put(T t, Till i) {}\n}\n"}},
         {"Box.java:1  class Box<T> {"}},
        {"TypeParameterRust",
         "src/lib.rs:Till",
         "T",
         {{"Cargo.toml", "[package]\nname = \"till\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub struct Till;\n\npub fn put<T>(_t: T, _i: Till) {}\n"}},
         {"src/lib.rs:3  pub fn put<T>(_t: T, _i: Till) {}"}},
        {"TypeParameterGo",
         "till/a.go:Till",
         "T",
         {{"till/a.go", "package till\n\ntype Till struct{}\n\nfunc put[T any](t T, i Till) {}\n"}},
         {"till/a.go:5  func put[T any](t T, i Till) {}"}},
        {"TypeParameterCpp",
         "a.cpp:Till",
         "T",
         {{"a.cpp", "struct Till {};\ntemplate <class T>\nvoid put(T t, Till i) {}\n"}},
         {"a.cpp:2  template <class T>"}},
        {"TypeParameterKotlin",
         "a.kt:Till",
         "T",
         {{"a.kt", "class Till\n\nfun <T> put(t: T, i: Till) {}\n"}},
         {"a.kt:3  fun <T> put(t: T, i: Till) {}"}},
        // A word of a comment is none that the receiver names.
        {"TypeParameterOfAReceiverGo",
         "till/a.go:Till",
         "Ghost",
         {{"till/a.go", "package till\n\ntype Till struct{}\n\ntype Box[T any] struct{ t T }\n\n"
                        "func (b Box[/* Ghost */ T]) Put(i Till) {}\n"}},
         {}},
        {"TypeParameterOfAnotherFunctionRust",
         "src/lib.rs:Till",
         "T",
         {{"Cargo.toml", "[package]\nname = \"till\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub struct Till;\n\npub fn put<T>(_t: T) {}\n\n"
                         "pub fn take(_i: Till) {}\n"}},
         {}},
    };
    return kCases;
}

class EngineMcpTakenFar : public McpFixture, public ::testing::WithParamInterface<TakenFar> {
protected:
    void serve() {
        for (const auto& [path, text] : GetParam().files) {
            spit(repo() / path, text);
        }
        start();
    }

    std::string rename(const std::string& more = "") {
        return call("rename", R"({"handle":")" + GetParam().handle + R"(","new_name":")" +
                                  GetParam().now + R"(","apply":true)" + more + "}")
            .text;
    }

    static std::string listed(const std::string& how, const std::vector<std::string>& lines) {
        std::string out = "`" + GetParam().now + "` is something else there too" + how + " (" +
                          std::to_string(lines.size()) + "):\n";
        for (const auto& line : lines) {
            out += "- " + line + "\n";
        }
        return out;
    }
};

TEST_P(EngineMcpTakenFar, StopsWhatWouldMeanSomethingElse) {
    const TakenFar& c = GetParam();
    serve();
    const auto done = rename();
    if (c.told.empty()) {
        EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
        const auto list = listed(", and may stand beside it", c.beside);
        EXPECT_EQ(done.find(c.beside.empty() ? "is something else there too" : list) ==
                      std::string::npos,
                  c.beside.empty())
            << list << "\n in\n"
            << done;
        return;
    }
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    const auto list = listed(", and one of them hides the other", c.told);
    EXPECT_NE(done.find(list), std::string::npos) << list << "\n in\n" << done;
    for (const auto& [path, text] : c.files) {
        EXPECT_EQ(slurp(repo() / path), text) << "nothing was written";
    }
}

// Each place that a list has, in either: the way out that the answer itself names.
TEST_P(EngineMcpTakenFar, IsWrittenWhereTheCallerNamesEach) {
    const TakenFar& c = GetParam();
    auto all = c.told;
    all.insert(all.end(), c.beside.begin(), c.beside.end());
    if (all.empty()) {
        return;
    }
    serve();
    std::string places;
    for (const auto& line : all) {
        places += (places.empty() ? "\"" : ",\"") + line.substr(0, line.find(' ')) + '"';
    }
    const auto done = rename(R"(,"keep":[)" + places + "]");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    const auto list = listed(", as keep says that it may be", all);
    // Of a line with a use of the symbol that use stays too, and then nothing hides it there.
    const std::string left = "proven uses among them, which still say `";
    EXPECT_TRUE(done.find(list) != std::string::npos || done.find(left) != std::string::npos)
        << list << "\n in\n"
        << done;
}

std::string name_of(const testing::TestParamInfo<TakenFar>& of) {
    return of.param.test;
}

INSTANTIATE_TEST_SUITE_P(Scope, EngineMcpTakenFar, ::testing::ValuesIn(of_a_scope()), name_of);
INSTANTIATE_TEST_SUITE_P(Library, EngineMcpTakenFar, ::testing::ValuesIn(of_a_library()), name_of);
INSTANTIATE_TEST_SUITE_P(Wins, EngineMcpTakenFar, ::testing::ValuesIn(of_what_wins()), name_of);

} // namespace
} // namespace ulsp::test
