// C#, Kotlin: a call that writes types, `Get<Row>(1)`, means a method that declares as many. One of
// C# that writes none means no method of which no parameter names the type: nothing says what that
// is.
#include "one_save.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;
using Lines = std::vector<std::string>;

/// What `from` calls, as `file:line of the method`; `?` in front of a guess.
Lines called(const Files& files, const std::string& from) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    Lines out;
    for (const auto& e : g.dump_edges()) {
        const auto call = e.find(" -calls");
        if (e.starts_with(from) && call == from.size()) {
            const bool certain = e.find("[resolved]") != std::string::npos;
            out.push_back((certain ? "" : "?") + e.substr(e.find("-> ") + 3));
        }
    }
    return out;
}

/// `Pipe` in two files, each with a `Get` of its own, and `run` in a method of the first.
Files parts(const std::string& run) {
    return {{"One.cs", "partial class Pipe {\n  object Get(int t) { return null; }\n"
                       "  void Run() { " +
                           run + " }\n}\n"},
            {"Two.cs", "partial class Pipe {\n  T Get<T>(int t) { return default; }\n}\n"}};
}

TEST(TypeCounts, TellThePartsOfAPartialClassApart) {
    EXPECT_EQ(called(parts("Get<int>(1);"), "One.cs:Pipe.Run"), Lines{"Two.cs:Pipe.Get"});
    EXPECT_EQ(called(parts("this.Get<int>(1);"), "One.cs:Pipe.Run"), Lines{"Two.cs:Pipe.Get"});
    EXPECT_EQ(called(parts("Get(1);"), "One.cs:Pipe.Run"), Lines{"One.cs:Pipe.Get"});
}

// `Pipe<T>` is another class, whatever its parts have.
TEST(TypeCounts, OfAClassSayWhichPartsAreOne) {
    const auto of = [](const std::string& types, const std::string& other, const char* call) {
        const auto type = [](const std::string& of_it) { return "partial class Pipe" + of_it; };
        return called({{"One.cs", type(types) + " {\n  void Run() { " + call + " }\n}\n"},
                       {"Two.cs", type(other) + " {\n  void Put(int t) {}\n}\n"}},
                      "One.cs:Pipe.Run");
    };
    const Lines certain{"Two.cs:Pipe.Put"};
    for (const auto* call : {"Put(1);", "this.Put(1);"}) {
        SCOPED_TRACE(call);
        EXPECT_EQ(of("", "", call), certain);
        EXPECT_EQ(of("<T>", "<T>", call), certain);
        EXPECT_EQ(of("<K, V>", "<K,V>", call), certain);
        EXPECT_NE(of("", "<T>", call), certain);
        EXPECT_NE(of("<T>", "", call), certain);
        EXPECT_NE(of("<T>", "<K, V>", call), certain);
    }
}

/// The method a call of `Run` means, by what it returns: one of `open`, `one` and `two`.
Lines meant(const std::string& methods, const std::string& call) {
    return called({{"Pipe.cs", "class Pipe {\n  void Run() { " + call +
                                   " }\n}\n"
                                   "static class Ext {\n" +
                                   methods + "}\n"}},
                  "Pipe.cs:Pipe.Run");
}

TEST(TypeCounts, AreThoseTheMethodDeclares) {
    const std::string none = "  public static void Till(int a) {}\n";
    const std::string one = "  public static void Till<T>(int a) {}\n";
    const std::string told = "  public static void Till<T>(List<T> a) {}\n";
    const Lines certain{"Pipe.cs:Ext.Till"};
    const Lines guess{"?Pipe.cs:Ext.Till"};
    EXPECT_EQ(meant(none, "Ext.Till(1);"), certain);
    EXPECT_EQ(meant(one, "Ext.Till<int>(1);"), certain);
    EXPECT_EQ(meant(one, "Ext.Till<List<int>>(1);"), certain);
    EXPECT_EQ(meant(told, "Ext.Till(1);"), certain);
    // The code is being written: what is there is still the likely one.
    EXPECT_EQ(meant(none, "Ext.Till<int>(1);"), guess);
    EXPECT_EQ(meant(one, "Ext.Till<int, int>(1);"), guess);
    EXPECT_EQ(meant(one, "Ext.Till(1);"), guess);
}

// The method is given a type, or loses it, and nothing else that other files read of it changes.
TEST(TypeCounts, OfAMethodAreNewsToWhoCallsIt) {
    const auto kotlin = [](const std::string& types) {
        return "class Box {\n  fun " + types + "get(x: Any) {}\n}\n";
    };
    const std::string csharp = "class Box { public void Get(object x) {} }\n";
    const std::string of_one = "class Box { public void Get<T>(T x) {} }\n";
    const std::pair<std::string, std::string> go{"go.kt", "fun go(b: Box) { b.get<Int>(1) }\n"};
    const std::pair<std::string, std::string> run{
        "run.cs", "class Run { void Go(Box b) { b.Get<int>(1); } }\n"};
    for (const auto& save : std::vector<test::Save>{
             {"Kotlin, one comes", {{"box.kt", kotlin("")}, go}, {{"box.kt", kotlin("<T> ")}}},
             {"Kotlin, it goes", {{"box.kt", kotlin("<T> ")}, go}, {{"box.kt", kotlin("")}}},
             {"C#, one comes", {{"box.cs", csharp}, run}, {{"box.cs", of_one}}},
             {"C#, it goes", {{"box.cs", of_one}, run}, {{"box.cs", csharp}}}}) {
        SCOPED_TRACE(save.name);
        test::leaves_what_a_fresh_graph_says(save, test::Start::extracted);
        test::leaves_what_a_fresh_graph_says(save, test::Start::restored);
    }
}

// What a parameter is called, and what it is when it is left out, tell no type.
TEST(TypeCounts, AreToldByTheTypesOfTheParametersAlone) {
    const auto till = [](const std::string& head) {
        return "  public static void Till" + head + " {}\n";
    };
    const Lines guess{"?Pipe.cs:Ext.Till"};
    for (const auto* head : {"<T>(int T)", "<T, U>(T U)", "<T>(object a, string label = \"T\")",
                             "<T>(object a = default(T))", "<T>(int a /* a T */)", "<T>(Shop.T a)",
                             "<T>(global::T a)", "<T>((int T, int U) a)", "<T>(Shop.T<int> a)",
                             "<T>(T<int> a)", "<T>(T::Row a)", "<T>(T.Row a)"}) {
        EXPECT_EQ(meant(till(head), "Ext.Till(1);"), guess) << head;
    }
    EXPECT_EQ(meant(till("<T>(string label = \"T\")"), "Ext.Till();"), guess);
    const Lines certain{"Pipe.cs:Ext.Till"};
    for (const auto* head : {"<T>(T a)", "<T>(T? a)", "<T>(params T[] all)", "<T>(Shop.Box<T> a)",
                             "<T>(Shop.Box<T>.Row a)", "<T>(shop::Box<T> a)", "<T>((T One, int) a)",
                             "<T, U>(Func<T, U> a)", "<T, U>(in T a, params U[] all)", "<T>(@T a)",
                             "<@T>(List<T> a)"}) {
        EXPECT_EQ(meant(till(head), "Ext.Till(1);"), certain) << head;
    }
}

// `Get<T>(T t = default)` can be left without its argument, and then nothing says what T is.
TEST(TypeCounts, OfACallWithoutArgumentsHaveToBeWritten) {
    const auto of = [](const std::string& call) {
        return called({{"One.cs", "partial class Pipe {\n  object Get() { return null; }\n"
                                  "  void Run() { " +
                                      call + " }\n}\n"},
                       {"Two.cs", "partial class Pipe {\n  T Get<T>(T t = default) { return t; }\n"
                                  "}\n"}},
                      "One.cs:Pipe.Run");
    };
    EXPECT_EQ(of("Get();"), Lines{"One.cs:Pipe.Get"});
    EXPECT_EQ(of("Get(1);"), Lines{"Two.cs:Pipe.Get"});
    EXPECT_EQ(of("Get<int>();"), Lines{"Two.cs:Pipe.Get"});
    // An extension has it from what it is called on, and stays the likely one.
    EXPECT_EQ(called({{"Pipe.cs", "class Box {}\nclass Pipe {\n  void Run(Box b) { b.Till(); }\n}\n"
                                  "static class Ext {\n"
                                  "  public static void Till<T>(this T a) {}\n}\n"}},
                     "Pipe.cs:Pipe.Run"),
              Lines{"?Pipe.cs:Ext.Till"});
}

TEST(TypeCounts, OfKotlinSayNothingWhereTheCallWritesNone) {
    const Files files{{"box.kt", "class Box<T>(val x: T) {\n  constructor() : this(TODO())\n"
                                 "  fun <R> map(f: (T) -> R): R = f(x)\n}\n"
                                 "class Till { fun map(n: Int) = n }\n"
                                 "fun <T> make(): T = TODO()\nfun make(n: Int): Int = n\n"
                                 "fun boxes() { Box<Int>(1) }\nfun empty() { Box<Int>() }\n"
                                 "fun typed() { make<Int>() }\nfun told(): Int { return make() }\n"
                                 "fun mapped(b: Box<Int>) { b.map<Int> { 1 } }\n"}};
    EXPECT_EQ(called(files, "box.kt:boxes"), Lines{"box.kt:Box"});
    EXPECT_EQ(called(files, "box.kt:empty"), Lines{"box.kt:Box"});
    EXPECT_EQ(called(files, "box.kt:typed"), Lines{"box.kt:make"});
    EXPECT_EQ(called(files, "box.kt:told"), Lines{"box.kt:make"});
    EXPECT_EQ(called(files, "box.kt:mapped"), Lines{"box.kt:Box.map"});
}

} // namespace
