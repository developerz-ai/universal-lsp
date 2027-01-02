// C++ scopes against each other: which of a using-declaration, a
// using-directive, a `using enum`, an alias, a local class and an argument's
// namespace a name in a nested scope means ([basic.lookup], [namespace.udir]).
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

using Files = std::map<std::string, std::string>;

/// What `from` (a qualified name) calls, reads or instantiates, as
/// "path:name" for a certain edge and "path:name?" for a candidate.
std::set<std::string> targets(const Files& files, const std::string& from) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::set<std::string> out;
    for (const auto& e : g.dump_edges()) {
        const auto name = e.find(":" + from + " -");
        const auto to = e.rfind("-> ");
        if (name == std::string::npos || name > to || e.find(" -contains[") != std::string::npos ||
            e.find(" -defines[") != std::string::npos) {
            continue;
        }
        out.insert(e.substr(to + 3) + (e.find("_candidate[") == std::string::npos ? "" : "?"));
    }
    return out;
}

std::set<std::string> targets(const std::string& source, const std::string& from) {
    return targets(Files{{"m.cpp", source}}, from);
}

using Found = std::set<std::string>;

// --- `using enum` and using-declarations (#316, #304, #278)

constexpr const char* kEnums = "namespace a { enum class Color { Red, Green }; }\n"
                               "namespace b { enum class Color { Red, Blue }; }\n";

TEST(CppScopes, UsingEnumTakesItsOwnBlockOnly) {
    EXPECT_EQ(
        targets(std::string(kEnums) +
                    "void run() { { using enum a::Color; auto x = Red; }\n"
                    "  { using enum b::Color; auto y = Blue; auto z = Green; } }\n",
                "run"),
        (Found{"m.cpp:a::Color", "m.cpp:a::Color::Red", "m.cpp:b::Color", "m.cpp:b::Color::Blue"}));
}

TEST(CppScopes, AnInnerUsingEnumHidesTheOuterOne) {
    EXPECT_EQ(targets(std::string(kEnums) + "void run() { using enum a::Color;\n"
                                            "  { using enum b::Color; auto x = Red; } }\n",
                      "run"),
              (Found{"m.cpp:a::Color", "m.cpp:b::Color", "m.cpp:b::Color::Red"}));
}

TEST(CppScopes, AnUnrelatedUsingEnumLeavesTheOuterName) {
    EXPECT_EQ(targets(std::string(kEnums) + "enum class Light { Amber };\nusing enum Light;\n"
                                            "void run() { using enum a::Color; auto x = Amber; }\n",
                      "run"),
              (Found{"m.cpp:Light::Amber", "m.cpp:a::Color"}));
    EXPECT_EQ(
        targets(std::string(kEnums) +
                    "namespace c { enum Light { Amber }; }\n"
                    "void run() { using c::Amber; { using enum a::Color; auto x = Amber; } }\n",
                "run"),
        (Found{"m.cpp:a::Color", "m.cpp:c::Light::Amber"}));
    // A local variable further out stays the one read, too.
    EXPECT_EQ(targets(std::string(kEnums) + "enum Light { Amber };\nvoid run(int Amber) {\n"
                                            "  { using enum a::Color; auto x = Amber; } }\n",
                      "run"),
              Found{"m.cpp:a::Color"});
}

TEST(CppScopes, UsingEnumNamesTheNearestEnum) {
    EXPECT_EQ(targets("enum class Color { Red };\n"
                      "namespace app { enum class Color { Red };\n"
                      "void run() { using enum Color; auto x = Red; } }\n",
                      "app::run"),
              (Found{"m.cpp:app::Color", "m.cpp:app::Color::Red"}));
}

TEST(CppScopes, AScopedEnumShowsNothingWithoutUsingEnum) {
    EXPECT_EQ(targets("enum class Color { Red };\nvoid run() { auto x = Red; }\n", "run"), Found{});
}

TEST(CppScopes, AClassTakesAnEnumsEnumerators) {
    EXPECT_EQ(targets(std::string(kEnums) + "struct Light { using enum a::Color;\n"
                                            "  auto now() { return Green; } };\n",
                      "Light::now"),
              (Found{"m.cpp:a::Color::Green"}));
}

TEST(CppScopes, ABlocksUsingDeclarationEndsWithTheBlock) {
    EXPECT_EQ(targets("namespace a { void f(); } namespace b { void f(); }\nusing a::f;\n"
                      "void run() { { using b::f; } f(); }\n",
                      "run"),
              (Found{"m.cpp:a::f", "m.cpp:b::f"})); // named by the using, not called
    EXPECT_EQ(targets("namespace a { void f(); } namespace b { void f(); }\nusing a::f;\n"
                      "void run() { { using b::f; f(); } }\n",
                      "run"),
              (Found{"m.cpp:b::f"}));
}

// --- a local class and an enclosing using-declaration (#279)

TEST(CppScopes, ALocalClassesOwnMemberComesBeforeAUsingAround) {
    EXPECT_EQ(
        targets("namespace a { void f(); }\n"
                "void run() { using a::f; struct Local { void f() {} void go() { f(); } }; }\n",
                "run::Local::go"),
        (Found{"m.cpp:run::Local::f"}));
    EXPECT_EQ(targets("namespace a { void f(); }\n"
                      "void run() { using a::f; struct Local { void go() { f(); } }; }\n",
                      "run::Local::go"),
              (Found{"m.cpp:a::f"}));
    EXPECT_EQ(targets("namespace a { void f(); }\nstruct Base { void f() {} };\n"
                      "void run() { using a::f; struct Local : Base { void go() { f(); } }; }\n",
                      "run::Local::go"),
              (Found{"m.cpp:Base::f"}));
}

// --- once-only headers read again (#310)

TEST(CppScopes, AOnceOnlyHeaderKeepsWhatItsUsingBound) {
    const Files files{{"a.hpp", "#pragma once\nnamespace a { void f(); }\n"},
                      {"use.hpp", "#pragma once\n#include \"a.hpp\"\nusing a::f;\n"},
                      {"first.hpp", "#pragma once\n#include \"use.hpp\"\n"},
                      {"m.cpp", "#include \"first.hpp\"\n#include \"use.hpp\"\n"
                                "#include \"a.hpp\"\n#include \"use.hpp\"\nvoid run() { f(); }\n"}};
    EXPECT_EQ(targets(files, "run"), (Found{"a.hpp:a::f"}));
    // The second inclusion adds nothing: an overload declared between is not bound.
    const Files later{{"a.hpp", "#pragma once\nnamespace a { void f(int); }\n"},
                      {"use.hpp", "#pragma once\nusing a::f;\n"},
                      {"more.hpp", "#pragma once\nnamespace a { void f(int, int); }\n"},
                      {"m.cpp",
                       "#include \"a.hpp\"\n#include \"use.hpp\"\n#include \"more.hpp\"\n"
                       "#include \"use.hpp\"\nvoid run() { f(1); }\nvoid two() { f(1, 2); }\n"}};
    EXPECT_EQ(targets(later, "run"), (Found{"a.hpp:a::f"}));
    EXPECT_FALSE(targets(later, "two").contains("more.hpp:a::f"));
}

TEST(CppScopes, AnIncludeGuardIsOnceOnlyToo) {
    const auto guard = [](const std::string& name, const std::string& text) {
        return "#ifndef " + name + "\n#define " + name + "\n" + text + "#endif\n";
    };
    EXPECT_EQ(targets(Files{{"a.hpp", guard("A_HPP", "namespace a { void f(); }\n")},
                            {"use.hpp", guard("USE_HPP", "#include \"a.hpp\"\nusing a::f;\n")},
                            {"m.cpp", "#include \"use.hpp\"\n#include \"use.hpp\"\n"
                                      "void run() { f(); }\n"}},
                      "run"),
              (Found{"a.hpp:a::f"}));
}

// --- alias chains across headers (#303)

TEST(CppScopes, AnAliasOfAnAliasFromASiblingHeader) {
    const Files files{{"lib.hpp", "#pragma once\nnamespace lib { namespace impl { void f(); } }\n"},
                      {"one.hpp", "#pragma once\nnamespace one = lib;\n"},
                      {"two.hpp", "#pragma once\nnamespace two = one::impl;\n"},
                      {"m.cpp", "#include \"lib.hpp\"\n#include \"one.hpp\"\n#include \"two.hpp\"\n"
                                "void run() { two::f(); }\n"
                                "void through() { using namespace two; f(); }\n"
                                "void bound() { using two::f; f(); }\n"}};
    for (const char* from : {"run", "through", "bound"}) {
        EXPECT_EQ(targets(files, from), (Found{"lib.hpp:lib::impl::f"})) << from;
    }
    // Read before the alias it names, it names nothing.
    const Files swapped{{"lib.hpp", "namespace lib { namespace impl { void f(); } }\n"},
                        {"one.hpp", "namespace one = lib;\n"},
                        {"two.hpp", "namespace two = one::impl;\n"},
                        {"m.cpp",
                         "#include \"lib.hpp\"\n#include \"two.hpp\"\n#include \"one.hpp\"\n"
                         "void run() { two::f(); }\n"}};
    EXPECT_FALSE(targets(swapped, "run").contains("lib.hpp:lib::impl::f"));
}

// --- using-directives and lexical scope (#301, #270)

TEST(CppScopes, ADirectivesNamesStandInTheCommonNamespace) {
    // `a::f` appears as if declared globally: `app::f` is nearer.
    EXPECT_EQ(targets("namespace a { void f(); }\n"
                      "namespace app { void f(); void run() { using namespace a; f(); } }\n",
                      "app::run"),
              (Found{"m.cpp:app::f"}));
    // `app::a::f` appears in `app`: as near as `app::f`, and both are meant.
    EXPECT_EQ(targets("namespace app { namespace a { void f(); } void f();\n"
                      "void run() { using namespace a; f(); } }\n",
                      "app::run"),
              (Found{"m.cpp:app::a::f?", "m.cpp:app::f?"}));
    // ... and nearer than the global one.
    EXPECT_EQ(targets("void f();\nnamespace app { namespace a { void f(); }\n"
                      "void run() { using namespace a; f(); } }\n",
                      "app::run"),
              (Found{"m.cpp:app::a::f"}));
}

TEST(CppScopes, ADirectiveHoldsInItsBlockAndAfterIt) {
    const std::string source = "namespace a { void f(); }\n"
                               "void run() { { using namespace a; } f(); }\n"
                               "void early() { f(); using namespace a; }\n"
                               "namespace in { using namespace a; void go() { f(); } }\n"
                               "void out() { f(); }\n";
    EXPECT_FALSE(targets(source, "run").contains("m.cpp:a::f"));
    EXPECT_FALSE(targets(source, "early").contains("m.cpp:a::f"));
    EXPECT_FALSE(targets(source, "out").contains("m.cpp:a::f"));
    EXPECT_EQ(targets(source, "in::go"), (Found{"m.cpp:a::f"}));
}

TEST(CppScopes, ADirectiveInAClassOrOfNothingProvesNothing) {
    EXPECT_FALSE(targets("namespace a { void f(); }\n"
                         "struct S { using namespace a; void go() { f(); } };\n",
                         "S::go")
                     .contains("m.cpp:a::f"));
    EXPECT_FALSE(targets(Files{{"a.hpp", "namespace a { void f(); }\n"},
                               {"m.cpp", "using namespace a;\nvoid run() { f(); }\n"}},
                         "run")
                     .contains("a.hpp:a::f"));
}

// --- qualified names (#300)

TEST(CppScopes, AQualifiedNameLooksInItsNamespaceFirst) {
    // The namespace's own declaration hides what its directives nominate.
    EXPECT_EQ(targets("namespace a { void f(); } namespace b { using namespace a; void f(); }\n"
                      "void run() { b::f(); }\n",
                      "run"),
              (Found{"m.cpp:b::f"}));
    EXPECT_EQ(targets("namespace a { void f(); } namespace b { using namespace a; }\n"
                      "void run() { b::f(); }\n",
                      "run"),
              (Found{"m.cpp:a::f"}));
    // Never one of the namespace around.
    EXPECT_EQ(targets("void f(); namespace b {}\nvoid run() { b::f(); }\n", "run"), Found{});
    EXPECT_EQ(
        targets("namespace app { void f(); namespace b {} void run() { b::f(); } }\n", "app::run"),
        Found{});
}

TEST(CppScopes, ALeadingColonColonStartsAtTheTop) {
    EXPECT_EQ(targets("void f(); namespace a { void g(); }\n"
                      "namespace app { void f(); namespace a { void g(); }\n"
                      "void run() { ::f(); ::a::g(); } }\n",
                      "app::run"),
              (Found{"m.cpp:f", "m.cpp:a::g"}));
}

// What a comment stands before `::` is not read: the path is neither the
// global one nor one through the comment's last word.
TEST(CppScopes, ACommentBeforeColonColonDoesNotMakeItGlobal) {
    const std::string lib = "void f(); namespace ns { void f(); } namespace note { void f(); }\n";
    for (const std::string call :
         {"ns/**/::f(); }\n", "ns /* a */ ::f(); }\n", "ns // note\n::f(); }\n"}) {
        auto code = lib + "void run() { ";
        code += call;
        const auto found = targets(code, "run");
        EXPECT_FALSE(found.contains("m.cpp:f")) << call;
        EXPECT_FALSE(found.contains("m.cpp:note::f")) << call;
    }
    EXPECT_FALSE(
        targets(lib + "int run() { return /* a */ ::f(); }\n", "run").contains("m.cpp:ns::f"));
    // A line that is all comment or directive stands before nothing.
    const std::string note = "  // a note longer than the reach of one look back, to be sure\n";
    EXPECT_EQ(targets(lib + "void run() {\n" + note + note + "#ifdef X\n::f(); }\n", "run"),
              (Found{"m.cpp:f"}));
}

// A word of the language is no scope: `const ::Till &` is the one at the top, which took `const`
// for what qualifies it, and had no edge.
TEST(CppScopes, AWordOfTheLanguageQualifiesNothing) {
    const std::string types =
        "struct Till { int id; };\nnamespace a { struct Till {}; }\nnamespace a {\n";
    for (const std::string use : {"int run(const ::Till &t) { return t.id; }",
                                  "int run() { extern ::Till t; return t.id; }",
                                  "int run(struct ::Till t) { return t.id; }",
                                  "int run() { static\n  ::Till t; return t.id; }"}) {
        const auto found = targets(types + use + "\n}\n", "a::run");
        EXPECT_TRUE(found.contains("m.cpp:Till")) << use;
        EXPECT_FALSE(found.contains("m.cpp:a::Till")) << use;
    }
}

TEST(CppScopes, TheFirstSegmentIsTheNearestNamespace) {
    // `a` is `app::a`, though only the outer one has `g`.
    EXPECT_FALSE(targets("namespace a { void g(); }\n"
                         "namespace app { namespace a {} void run() { a::g(); } }\n",
                         "app::run")
                     .contains("m.cpp:a::g"));
}

// --- argument-dependent lookup (#283)

TEST(CppScopes, AnArgumentBringsItsNamespace) {
    const std::string lib =
        "namespace lib { struct T {}; void f(T); void f(T, int); void g(int);\n"
        "  namespace deep { struct U : T {}; } enum class E { one }; void h(E);\n"
        "  T make(); }\n";
    EXPECT_EQ(targets(lib + "void run(lib::T t) { f(t); }\n", "run"),
              (Found{"m.cpp:lib::T", "m.cpp:lib::f"}));
    // A base's namespace counts.
    EXPECT_TRUE(
        targets(lib + "void run(lib::deep::U u) { f(u); }\n", "run").contains("m.cpp:lib::f"));
    EXPECT_TRUE(targets(lib + "void run(lib::E e) { h(e); }\n", "run").contains("m.cpp:lib::h"));
    // `int` has none.
    EXPECT_FALSE(targets(lib + "void run(lib::T t) { g(1); }\n", "run").contains("m.cpp:lib::g"));
    // A block's own declaration, a member and parentheses each stop it.
    EXPECT_FALSE(targets(lib + "struct S { void f(int); void go(lib::T t) { f(t); } };\n", "S::go")
                     .contains("m.cpp:lib::f"));
    EXPECT_FALSE(targets(lib + "void run(lib::T t) { (f)(t); }\n", "run").contains("m.cpp:lib::f"));
}

TEST(CppScopes, ATemplateCallBringsItsArgumentsNamespace) {
    const std::string lib = "namespace lib { struct T {}; template <int N> void get(T); }\n";
    EXPECT_TRUE(
        targets(lib + "void run(lib::T t) { get<0>(t); }\n", "run").contains("m.cpp:lib::get"));
    EXPECT_EQ(targets("template <class T> void put(T);\nvoid run() { put<int>(1); }\n", "run"),
              (Found{"m.cpp:put"}));
    EXPECT_EQ(targets("int cast(int);\nint run(long x) { return static_cast<int>(x); }\n", "run"),
              Found{});
}

// --- linkage blocks (#263)

TEST(CppScopes, ALinkageBlockIsNoScope) {
    EXPECT_EQ(targets("extern \"C\" {\nvoid f();\nint limit;\n}\nvoid run() { f(); }\n"
                      "int get() { return limit; }\n",
                      "run"),
              (Found{"m.cpp:f"}));
    EXPECT_EQ(targets("namespace a { void f(); }\nextern \"C\" {\nusing a::f;\n}\n"
                      "void run() { f(); }\n",
                      "run"),
              (Found{"m.cpp:a::f"}));
    EXPECT_EQ(targets("namespace a { void f(); }\nextern \"C++\" {\nusing namespace a;\n"
                      "namespace b = a;\n}\nvoid run() { f(); }\nvoid two() { b::f(); }\n",
                      "run"),
              (Found{"m.cpp:a::f"}));
    EXPECT_EQ(targets("namespace a { void f(); }\nextern \"C++\" {\nnamespace b = a;\n}\n"
                      "void two() { b::f(); }\n",
                      "two"),
              (Found{"m.cpp:a::f"}));
}

TEST(CppScopes, AStaticInALinkageBlockIsItsFiles) {
    const Files files{{"a.cpp", "extern \"C\" {\nstatic void helper() {}\n}\n"
                                "namespace { extern \"C\" { void hidden() {} } }\n"},
                      {"m.cpp", "void run() { helper(); hidden(); }\n"}};
    EXPECT_EQ(targets(files, "run"), Found{});
}

// --- receivers (#228)

TEST(CppScopes, AReceiverKeepsTheDeclarationItsTypeNames) {
    const std::string two = "namespace a { struct Store { void get(); }; }\n"
                            "namespace b { struct Store { void get(); }; }\n";
    EXPECT_TRUE(targets(two + "void run(b::Store& s) { s.get(); }\n", "run")
                    .contains("m.cpp:b::Store::get"));
    EXPECT_FALSE(targets(two + "void run(b::Store& s) { s.get(); }\n", "run")
                     .contains("m.cpp:a::Store::get"));
    const auto inner =
        targets(two + "using a::Store;\n"
                      "void run() { struct Store { void get() {} }; Store s; s.get(); }\n",
                "run");
    EXPECT_TRUE(inner.contains("m.cpp:run::Store::get")) << inner.size();
    EXPECT_FALSE(inner.contains("m.cpp:a::Store::get"));
    const Files files{{"a.hpp", "struct Store { void get(); };\n"},
                      {"b.hpp", "struct Store { void get(); };\n"},
                      {"m.cpp", "#include \"b.hpp\"\nvoid run(Store& s) { s.get(); }\n"}};
    EXPECT_FALSE(targets(files, "run").contains("a.hpp:Store::get"));
    EXPECT_TRUE(targets(files, "run").contains("b.hpp:Store::get"));
}

// --- the forms #160 lists that no suite above pins

TEST(CppScopes, AUsingThroughTwoIncludeLevels) {
    const Files files{{"a.hpp", "namespace a { void f(); }\n"},
                      {"use.hpp", "#include \"a.hpp\"\nusing a::f;\n"},
                      {"wrap.hpp", "#include \"use.hpp\"\n"},
                      {"m.cpp", "#include \"wrap.hpp\"\nvoid run() { f(); }\n"}};
    EXPECT_EQ(targets(files, "run"), (Found{"a.hpp:a::f"}));
}

TEST(CppScopes, ADirectiveOfAFileNotIncludedAddsNothing) {
    const Files files{{"b.hpp", "namespace b { void g(); }\n"},
                      {"far.hpp", "namespace a { void f(); } namespace b { using namespace a; }\n"},
                      {"m.cpp", "#include \"b.hpp\"\nusing namespace b;\nvoid run() { f(); }\n"}};
    EXPECT_FALSE(targets(files, "run").contains("far.hpp:a::f"));
}

TEST(CppScopes, ANamespacesFunctionIsNoMemberOfAValue) {
    EXPECT_EQ(targets("namespace client { void notify(); }\nvoid client::notify() {}\n"
                      "struct W { int client; };\nvoid run(W w) { w.client.notify(); }\n",
                      "run"),
              (Found{"m.cpp:W", "m.cpp:W::client"}));
}

TEST(CppScopes, ATransitiveDirectiveAfterTheCallAddsNothing) {
    EXPECT_FALSE(targets("namespace a { void f(); } namespace relay {}\nusing namespace relay;\n"
                         "void run() { f(); }\nnamespace relay { using namespace a; }\n",
                         "run")
                     .contains("m.cpp:a::f"));
}

/// #256: a declaration in an arm without braces is no write of the outer name,
/// and an array bound is a read.
TEST(CppScopes, AnArmsDeclarationWritesNothingOutside) {
    const auto found = [](const std::string& body) {
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(
            g, {{"m.cpp", "int f();\nstruct S { int x; void run(bool b) { " + body + " } };\n"}});
        return test::reference_edges(g);
    };
    EXPECT_NE(found("if (b) int x = f();").find("m.cpp:S::run -calls[resolved]-> m.cpp:f"),
              std::string::npos);
    const auto writes = [](const std::string& body) {
        const auto text = "int x;\nvoid run(bool b) { " + body + " }\n";
        const auto facts =
            extract::extract_file_facts(*test::detect("m.cpp", text), text, {}).value();
        return std::ranges::count(facts.refs.context, extract::RefContext::write);
    };
    for (const char* arm : {"if (b) ", "while (b) ", "if (b) {} else "}) {
        EXPECT_EQ(writes(arm + std::string("x = 0;")), 1) << arm;
        EXPECT_EQ(writes(arm + std::string("int x = 0;")), 0) << arm;
    }
}

TEST(CppScopes, AnArrayBoundIsRead) {
    EXPECT_EQ(targets("enum { kSize = 4 };\nvoid run() { int a[kSize]; }\n", "run"),
              (Found{"m.cpp:kSize"}));
    EXPECT_EQ(targets("enum { n = 4 };\nvoid run(int n) { int a[n]; }\n", "run"), Found{});
}

// An init-capture is a name of the lambda's body: the next initializer
// still sees the name outside ([expr.prim.lambda.capture]).
TEST(CppScopes, AnInitCaptureIsNotSeenByTheNextInitializer) {
    EXPECT_EQ(targets("int f();\nvoid run() { auto l = [f = 0, y = f()] { return y; }; }\n", "run"),
              (Found{"m.cpp:f"}));
    EXPECT_EQ(targets("int f();\nvoid run() { auto l = [f = 0] { return f(); }; }\n", "run"),
              Found{});
}

} // namespace
