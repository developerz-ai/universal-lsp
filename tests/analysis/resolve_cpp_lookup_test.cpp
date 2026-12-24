// C++ name lookup rules no using-form suite pins: nearest scope first, aliases
// bound where declared, inline namespaces, argument-dependent lookup, and the
// evidence a certain edge needs.
#include "cpp_targets.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

using Files = std::map<std::string, std::string>;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

/// Any edge, certain or candidate, from `from` to `to`.
bool reaches(const CodeGraph& g, const std::string& from, const std::string& to) {
    return std::ranges::any_of(g.dump_edges(), [&](const std::string& e) {
        return e.starts_with(from + " -") && e.ends_with("-> " + to);
    });
}

void expect_call(const std::string& source, const std::string& from, const std::string& to) {
    SCOPED_TRACE(source);
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", source}});
    EXPECT_TRUE(has_edge(g, "main.cpp:" + from + " -calls[resolved]-> main.cpp:" + to))
        << test::reference_edges(g);
}

TEST(Resolve, CppAliasIsVisibleAfterItsDeclarationInItsScope) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace lib { void f() {} }\n"
                                "void early() { fs::f(); }\n"
                                "namespace outer { namespace fs = lib; void in() { fs::f(); } }\n"
                                "void after() { fs::f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:outer::in -calls[resolved]-> main.cpp:lib::f"))
        << test::reference_edges(g);
    EXPECT_FALSE(reaches(g, "main.cpp:early", "main.cpp:lib::f"));
    EXPECT_FALSE(reaches(g, "main.cpp:after", "main.cpp:lib::f"));
}

TEST(Resolve, CppAliasForms) {
    // A nearer real namespace of the alias's name wins.
    expect_call("namespace lib { void f(); }\nnamespace fs = lib;\n"
                "namespace app { namespace fs { void f(); } void run() { fs::f(); } }\n",
                "app::run", "app::fs::f");
    // Declaring the same alias twice is legal.
    expect_call("namespace lib { void f(); }\nnamespace fs = lib;\nnamespace fs = lib;\n"
                "void run() { fs::f(); }\n",
                "run", "lib::f");
    // `inner` is looked up where `sub` names it, not where `fs` was declared.
    expect_call("namespace target { void f(); }\nnamespace lib {}\nnamespace fs = lib;\n"
                "namespace lib { namespace inner = target; }\nnamespace sub = fs::inner;\n"
                "void run() { sub::f(); }\n",
                "run", "target::f");
    // Bound at its declaration: it does not see itself.
    expect_call("namespace A { namespace B { void f(); } }\n"
                "namespace N { namespace A = A::B; void run() { A::f(); } }\n",
                "N::run", "A::B::f");
    // Inside the body of a namespace another one follows with a directive.
    expect_call("namespace lib { void f(); }\n"
                "namespace b { namespace fs = lib; using namespace fs; }\n"
                "using namespace b;\nvoid run() { f(); }\n",
                "run", "lib::f");
}

TEST(Resolve, CppConflictingAliasesAreNotCertain) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.hpp", "namespace one { void f(); }\nnamespace fs = one;\n"},
                   {"b.hpp", "namespace two { void f(); }\nnamespace fs = two;\n"},
                   {"main.cpp", "#include \"a.hpp\"\n#include \"b.hpp\"\n"
                                "void run() { fs::f(); }\n"}});
    EXPECT_EQ(test::reference_edges(g).find("main.cpp:run -calls[resolved]"), std::string::npos)
        << test::reference_edges(g);
    EXPECT_TRUE(reaches(g, "main.cpp:run", "a.hpp:one::f"));
    EXPECT_TRUE(reaches(g, "main.cpp:run", "b.hpp:two::f"));
}

TEST(Resolve, CppInlineNamespaceMembersBelongToTheEnclosingNamespace) {
    expect_call("namespace a { inline namespace v1 { int f(); } namespace v0 { int f(); } }\n"
                "int run() { return a::f(); }\n",
                "run", "a::v1::f");
    expect_call("namespace a::inline v1 { int f(); }\nusing namespace a;\n"
                "int run() { return f(); }\n",
                "run", "a::v1::f");
    expect_call("namespace a { inline namespace v1 { int f(); } }\nusing a::f;\n"
                "int run() { return f(); }\n",
                "run", "a::v1::f");
}

TEST(Resolve, CppArgumentDependentLookup) {
    expect_call("namespace ns { struct X {}; void f(X); }\nnamespace other { void f(int); }\n"
                "void run() { ns::X x; f(x); }\n",
                "run", "ns::f");
    expect_call("namespace ns { struct X {}; void f(const X&); }\n"
                "void run(const ns::X& x) { f(x); }\n",
                "run", "ns::f");
    expect_call("namespace ns { struct X {}; void f(X); }\nvoid run() { f(ns::X{}); }\n", "run",
                "ns::f");
    // A base class's namespace is associated too.
    expect_call("namespace ns { struct B {}; void f(const B&); }\nstruct D : ns::B {};\n"
                "void run(const D& d) { f(d); }\n",
                "run", "ns::f");
}

TEST(Resolve, CppArgumentDependentLookupOnlyWhereItApplies) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    const std::string ns = "namespace ns { struct X {}; void f(X); }\n";
    test::load(g,
               {{"member.cpp", ns + "struct S { void f(ns::X); void run(ns::X x) { f(x); } };\n"},
                {"local.cpp", ns + "void run(ns::X x) { auto f = [](ns::X) {}; f(x); }\n"},
                {"overloads.cpp", ns + "void f(int);\nvoid run(ns::X x) { f(x); }\n"},
                {"unknown.cpp", ns + "void run(ns::X x) { f(x, make()); }\n"},
                {"unseen.cpp", "void run(int x) { f(x); }\n"}});
    EXPECT_TRUE(has_edge(g, "member.cpp:S::run -calls[resolved]-> member.cpp:S::f"))
        << test::reference_edges(g);
    EXPECT_FALSE(reaches(g, "local.cpp:run", "local.cpp:ns::f"));
    EXPECT_TRUE(has_edge(g, "overloads.cpp:run -calls_candidate[heuristic of 2]-> "
                            "overloads.cpp:ns::f"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "unknown.cpp:run -calls_candidate[heuristic of 1]-> "
                            "unknown.cpp:ns::f"))
        << test::reference_edges(g);
    EXPECT_EQ(test::reference_edges(g).find("unseen.cpp:run -calls[resolved]"), std::string::npos);
}

TEST(Resolve, CppNearestDeclarationWins) {
    // A local class's own member, not the using-declaration around the class.
    expect_call("namespace a { void f() {} }\n"
                "void run() { using a::f; struct L { void f() {} void g() { f(); } }; }\n",
                "run::L::g", "run::L::f");
    // `using enum` binds the enumerators it has, and no other name.
    expect_call("namespace a { void f() {} }\nenum class Color { red };\nusing a::f;\n"
                "void run() { using enum Color; f(); }\n",
                "run", "a::f");
    // The namespace's own name, before the one a directive brings from outside it.
    expect_call("namespace a { void f(); }\nusing namespace a;\n"
                "namespace n { void f(); void run() { f(); } }\n",
                "n::run", "n::f");
    // A same-file definition through a directive, in a lambda and a local class.
    expect_call("namespace a { void f() {} }\n"
                "void run() { using namespace a; auto l = [] { f(); }; }\n",
                "run", "a::f");
    expect_call("namespace a { void f() {} }\n"
                "void run() { using namespace a; struct L { void g() { f(); } }; }\n",
                "run::L::g", "a::f");
}

TEST(Resolve, CppLocalNamesHideDefinitions) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "void f() {}\nclass Store {};\n"
                                "void call() { auto f = [] {}; f(); }\n"
                                "template <class Store> void generic(Store s) {}\n"
                                "void alias() { using Store = int; Store s; }\n"
                                "void plain() { f(); Store s; }\n"}});
    EXPECT_FALSE(reaches(g, "main.cpp:call", "main.cpp:f")) << test::reference_edges(g);
    EXPECT_FALSE(reaches(g, "main.cpp:generic", "main.cpp:Store"));
    EXPECT_FALSE(reaches(g, "main.cpp:alias", "main.cpp:Store"));
    EXPECT_TRUE(has_edge(g, "main.cpp:plain -calls[resolved]-> main.cpp:f"));
    EXPECT_TRUE(has_edge(g, "main.cpp:plain -references[resolved]-> main.cpp:Store"));
    // Not in a class template either, for the alias of a function beside it.
    CodeGraph c{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(c, {{"main.cpp", "class Store {};\nvoid alias() { using Store = int; Store s; }\n"
                                "template <class Store> struct Box { void put(Store s) {} };\n"}});
    EXPECT_FALSE(reaches(c, "main.cpp:Box::put", "main.cpp:Store")) << test::reference_edges(c);
}

// #154: a template parameter hides every outer declaration of its name for
// the extent of the template, and nothing beyond it.
TEST(Resolve, CppTemplateParameterHidesOuterDeclarations) {
    const std::string fn = "#pragma once\n"
                           "namespace app::types { class Fn { public: void run(); }; }\n";
    for (const std::string body :
         {"struct Store { template <bool Out, typename Fn> void each(int n, Fn&& fn) "
          "{ fn(n); } };",
          "struct Store { template <class Fn> void each(Fn fn) { fn.run(); Fn copy = fn; } };",
          "template <typename Fn> struct Store { Fn kept; void each(Fn fn) { fn.run(); } };",
          "struct Store { template <template <class> class Fn> void each(Fn<int> fn) { } };",
          "struct Store { template <class... Fn> void each(Fn... fn) { } };",
          "struct Store { void each() { auto l = []<class Fn>(Fn fn) { fn.run(); }; } };"}) {
        for (const bool included : {false, true}) {
            SCOPED_TRACE(body + (included ? " (included)" : ""));
            CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
            const std::string prelude =
                included ? "#include \"generator.hpp\"\nusing namespace app::types;\n" : "";
            test::load(g, {{"generator.hpp", fn},
                           {"store.hpp",
                            "#pragma once\n" + prelude + "namespace app::tpl { " + body + " }\n"}});
            const auto edges = test::reference_edges(g);
            EXPECT_EQ(edges.find("app::types::Fn"), std::string::npos) << edges;
        }
    }
}

TEST(Resolve, CppTemplateParameterHidesNothingElse) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"main.cpp", "class Fn { public: void run(); };\nclass Other {};\n"
                             "template <class Fn> void first(Fn fn) {}\n"
                             "void after(Fn& fn) { fn.run(); }\n"
                             "template <class T = Other> void fallback() {}\n"
                             "template <class Fn = Fn> void same_name() {}\n"
                             "template <template <class Other> class C> void nested(Other) {}\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_FALSE(reaches(g, "main.cpp:first", "main.cpp:Fn")) << edges;
    EXPECT_TRUE(has_edge(g, "main.cpp:after -references[resolved]-> main.cpp:Fn")) << edges;
    EXPECT_TRUE(has_edge(g, "main.cpp:after -calls[resolved]-> main.cpp:Fn::run")) << edges;
    // A default is read before the parameter it belongs to is visible. Both
    // references sit outside the function definition: the file's own.
    EXPECT_TRUE(has_edge(g, "main.cpp -references[resolved]-> main.cpp:Other")) << edges;
    EXPECT_TRUE(has_edge(g, "main.cpp -references[resolved]-> main.cpp:Fn")) << edges;
    EXPECT_TRUE(has_edge(g, "main.cpp:nested -references[resolved]-> main.cpp:Other")) << edges;
}

TEST(Resolve, CppClassScopeDirectiveIsRejected) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.hpp", "namespace a { void f() {} }\n"},
                   {"main.cpp", "#include \"a.hpp\"\n"
                                "struct X { using namespace a; void run() { f(); } };\n"}});
    EXPECT_FALSE(has_edge(g, "main.cpp:X::run -calls[resolved]-> a.hpp:a::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppDirectiveInAFunctionBodyDoesNotExtendItsNamespace) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.hpp", "namespace a { void f() {} }\n"
                             "namespace b { inline void g() { using namespace a; } }\n"},
                   {"main.cpp", "#include \"a.hpp\"\nusing namespace b;\nvoid run() { f(); }\n"}});
    EXPECT_FALSE(reaches(g, "main.cpp:run", "a.hpp:a::f")) << test::reference_edges(g);
}

TEST(Resolve, CppHeaderUsingInANamespaceReachesItsReopening) {
    for (const std::string form : {"using a::f;", "using namespace a;"}) {
        SCOPED_TRACE(form);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"a.hpp", "namespace a { void f() {} }\n"},
                       {"use.hpp", "#include \"a.hpp\"\nnamespace client { " + form + " }\n"},
                       {"wrap.hpp", "#include \"use.hpp\"\n"},
                       {"main.cpp", "#include \"wrap.hpp\"\n"
                                    "namespace client { void run() { f(); } }\n"
                                    "void outside() { f(); }\n"}});
        EXPECT_TRUE(has_edge(g, "main.cpp:client::run -calls[resolved]-> a.hpp:a::f"))
            << test::reference_edges(g);
        EXPECT_FALSE(reaches(g, "main.cpp:outside", "a.hpp:a::f"));
    }
}

TEST(Resolve, CppUsingEnumResolvesTheEnumWhereItIsNamed) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace n { enum class E { value }; using  enum E;\n"
                                "E run() { return value; } }\n"
                                "enum Plain { one };\nPlain plain() { return one; }\n"
                                "enum class Scoped { two };\nint scoped() { return two; }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:n::run -reads[resolved]-> main.cpp:n::E::value"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:plain -reads[resolved]-> main.cpp:Plain::one"));
    EXPECT_FALSE(reaches(g, "main.cpp:scoped", "main.cpp:Scoped::two"));
}

TEST(Resolve, CppIncludeOnceBindsTheOverloadsOfItsFirstInclude) {
    for (const std::string guard : {"#pragma once\n", "#ifndef USE_H\n#define USE_H\n"}) {
        SCOPED_TRACE(guard);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        const std::string end = guard.starts_with("#pragma") ? "" : "#endif\n";
        test::load(g, {{"use.hpp", guard + "using a::f;\n" + end},
                       {"main.cpp", "namespace a { void f() {} }\n#include \"use.hpp\"\n"
                                    "namespace a { void f(int) {} }\n#include \"use.hpp\"\n"
                                    "void run() { f(); }\n"}});
        EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:a::f"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, CppStaticDeclarationInAHeaderNeedsAnInclude) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"box.hpp", "namespace detail { static int helper(); }\n"},
                   {"in.cpp", "#include \"box.hpp\"\nint run() { return detail::helper(); }\n"},
                   {"out.cpp", "int run() { return detail::helper(); }\n"}});
    EXPECT_TRUE(has_edge(g, "in.cpp:run -calls[resolved]-> box.hpp:detail::helper"))
        << test::reference_edges(g);
    EXPECT_FALSE(reaches(g, "out.cpp:run", "box.hpp:detail::helper"));
}

// #228: `other::Store s` was bound as `Store`, and borrowed lib::Store.
TEST(Resolve, CppReceiverKeepsItsQualifiedType) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib.hpp", "namespace lib { class Store { public: int size(); }; }\n"},
                   {"other.hpp", "namespace other { class Store { public: int size(); }; }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\n#include \"other.hpp\"\n"
                                "using namespace lib;\n"
                                "int run(const Store& a) { other::Store s; return s.size(); }\n"
                                "int missing() { gone::Store s; return s.size(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> other.hpp:other::Store::size"))
        << test::reference_edges(g);
    EXPECT_FALSE(reaches(g, "main.cpp:run", "lib.hpp:lib::Store::size"));
    EXPECT_FALSE(has_edge(g, "main.cpp:missing -calls[resolved]-> lib.hpp:lib::Store::size"));
    EXPECT_FALSE(has_edge(g, "main.cpp:missing -calls[heuristic]-> lib.hpp:lib::Store::size"));
}

TEST(Resolve, CppConditionalEvidenceIsNotCertain) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib.hpp", "#pragma once\nnamespace lib { class Store {}; void f(); }\n"},
                   {"on.hpp", "#pragma once\n#if ENABLE\nusing namespace lib;\n#endif\n"},
                   {"main.cpp", "#include \"lib.hpp\"\n#include \"on.hpp\"\n"
                                "void run(const Store&) { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls_candidate[heuristic of 1]-> lib.hpp:lib::f"))
        << test::reference_edges(g);
    EXPECT_TRUE(
        has_edge(g, "main.cpp:run -references_candidate[heuristic of 1]-> lib.hpp:lib::Store"));
}

TEST(Resolve, CppUsingOfAnExternalNameHidesWorkspaceNamesakes) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "#include <vector>\nusing std::swap;\nvoid run() { swap(); }\n"},
                   {"other.cpp", "void swap() {}\n"}});
    EXPECT_FALSE(reaches(g, "main.cpp:run", "other.cpp:swap")) << test::reference_edges(g);
}

TEST(Resolve, CppUnseenNamesakesAreNeverCertain) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"unseen.hpp", "namespace lib { class Only {}; }\n"},
                   {"main.cpp", "using namespace lib;\nvoid run(const Only&) {}\n"}});
    EXPECT_TRUE(
        has_edge(g, "main.cpp:run -references_candidate[heuristic of 1]-> unseen.hpp:lib::Only"))
        << test::reference_edges(g);
}

/// An argument whose type is unknown takes nothing away from the function
/// ordinary lookup found; it only leaves doubt about one it did not find.
TEST(Resolve, CppArgumentLookupAddsNoDeclarationOfTheFunctionDefinedHere) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.hpp", "namespace n { struct P {}; bool good(const P& p); }\n"},
                   {"a.cpp", "#include \"a.hpp\"\nnamespace n {\n"
                             "bool good(const P& p) { return true; }\n"
                             "bool run(const P& p) { return good(p); }\n}\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("a.cpp:n::run -calls[resolved]-> a.cpp:n::good\n"), std::string::npos)
        << edges;
    EXPECT_EQ(edges.find("_candidate"), std::string::npos) << edges;
}

TEST(Resolve, CppUnknownArgumentKeepsAnOrdinaryResult) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.cpp", "namespace n {\nstruct P {};\nbool good(const P& p, int n);\n"
                             "bool run(const P& p) { return good(p, unknown.size()); }\n}\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("a.cpp:n::run -calls[resolved]-> a.cpp:n::good\n"), std::string::npos)
        << edges;
}

/// Two branches of one `#if` are never read together. A declaration under an
/// `#if` the reference is not in may not be read: only the same condition, or
/// a branch around both, says that it is.
TEST(Resolve, CppDeclarationInAnotherBranchIsNeverTheOneMeant) {
    const auto certain = [](const Files& files) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        const auto edges = test::reference_edges(g);
        return edges.find("main.cpp:run -calls[resolved]-> ") != std::string::npos;
    };
    const std::string run = "void run() { f(1); }\n";
    const std::string f = "void f(int);\n";
    EXPECT_TRUE(certain({{"main.cpp", "#if A\n" + f + run + "#endif\n"}}));
    EXPECT_FALSE(certain({{"main.cpp", "#if A\n" + f + "#else\n" + run + "#endif\n"}}));
    EXPECT_FALSE(certain({{"main.cpp", "#if A\n" + f + "#elif B\n" + run + "#endif\n"}}));
    EXPECT_FALSE(certain(
        {{"main.cpp", "#if A\n" + f + "#elif B\n#else\n#if C\n" + run + "#endif\n#endif\n"}}));
    EXPECT_FALSE(certain({{"main.cpp", "#if A\n#if B\n" + f + "#endif\n" + run + "#endif\n"}}));
    EXPECT_TRUE(certain({{"main.cpp", "#if A\n" + f + "#endif\n#if A\n" + run + "#endif\n"}}));
    EXPECT_TRUE(certain({{"main.cpp", f + "#if A\n#else\n" + run + "#endif\n"}}));

    // The same for what an include in a branch brings in.
    const std::string include = "#include \"f.hpp\"\n";
    const auto with = [&](const std::string& main, const std::string& header) {
        return certain({{"f.hpp", header}, {"main.cpp", main}});
    };
    EXPECT_TRUE(with("#if A\n" + include + run + "#endif\n", f));
    EXPECT_FALSE(with("#if A\n" + include + "#else\n" + run + "#endif\n", f));
    EXPECT_TRUE(with("#if A\n" + include + "#else\n" + include + run + "#endif\n", f));
}

/// Under an `#if` a name hides an outer one only for what shares its branch.
TEST(Resolve, CppConditionalDeclarationHidesOnlyWithinItsBranch) {
    const std::string outer = "void f();\nnamespace n {\n";
    const auto edges = [](const std::string& source) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"main.cpp", source}});
        return test::reference_edges(g);
    };
    const std::string inner = "main.cpp:n::run -calls[resolved]-> main.cpp:n::f\n";
    const std::string global = "main.cpp:n::run -calls[resolved]-> main.cpp:f\n";
    EXPECT_EQ(edges(outer + "#if A\nvoid f();\nvoid run() { f(); }\n#endif\n}\n"), inner);
    EXPECT_EQ(edges(outer + "#if A\nvoid f();\n#else\nvoid run() { f(); }\n#endif\n}\n"), global);
    const auto open = edges(outer + "#if A\nvoid f();\n#endif\nvoid run() { f(); }\n}\n");
    EXPECT_EQ(open.find("-calls["), std::string::npos) << open;
    EXPECT_NE(open.find("-calls_candidate[heuristic of 2]-> main.cpp:n::f"), std::string::npos)
        << open;
}

// `using ::go;`, as `using ::memcpy;`: the global one, further in or where it is anyway.
TEST(CppLookup, AUsingOfAGlobalNameIsThatName) {
    const Files files{{"go.hpp", "void go(int);\nnamespace n { void go(int); void copy(int); }\n"},
                      {"main.cpp",
                       "#include \"go.hpp\"\n"
                       "namespace q { void go(int); void in() { using ::go; go(1); } }\n"
                       "namespace r { using ::go; void in() { go(1); } }\n"
                       "namespace s { using ::copy; void in() { copy(1); } }\n"
                       "using ::go;\nvoid run() { go(1); }\n"
                       "struct A { void in() { go(1); } };\n"}};
    for (const std::string from : {"q::in", "r::in", "run", "A::in"}) {
        EXPECT_EQ(test::targets(files, "main.cpp:" + from), test::Targets{"go.hpp:1"}) << from;
    }
    // One the workspace does not have is bound all the same: no `n::copy`.
    EXPECT_EQ(test::targets(files, "main.cpp:s::in"), test::Targets{});
}

/// `run` calls the `f` of six namespaces, each of which has it from the next one, said
/// `times` times: by a using-declaration, or through an alias of a namespace in it.
std::uint64_t said(int times, bool alias) {
    std::string code = "namespace n0 { namespace in { void f(int); } void f(int); }\n";
    for (int i = 1; i <= 6; ++i) {
        const auto of = "n" + std::to_string(i - 1);
        code += "namespace n" + std::to_string(i) + " {\n";
        for (int t = 0; t < times; ++t) {
            code += alias ? "namespace in = " + of + "::in;\n" : "using " + of + "::f;\n";
        }
        code += "}\n";
    }
    code += std::string("void run() { n6::") + (alias ? "in::" : "") + "f(1); }\n";
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", code}});
    EXPECT_EQ(test::targets(g), test::Targets{"main.cpp:1"}) << code;
    return g.resolver().stats().candidates_examined;
}

// Said again it is followed once, not once for each way through them (times^6).
TEST(CppLookup, WhatIsSaidAgainIsFollowedOnce) {
    for (const bool alias : {false, true}) {
        const auto once = said(1, alias);
        EXPECT_GT(once, 0U);
        EXPECT_LE(said(8, alias), once * 12) << alias;
    }
}

// Of one namespace the last says all; two that the path means in turn are both bound.
TEST(CppLookup, AUsingSaidAgainMayMeanAnotherNamespace) {
    const std::string code = "namespace a { void f(int); }\nnamespace q {\nusing a::f;\n"
                             "namespace a { void f(char*); }\nusing a::f;\n}\n"
                             "void run() { q::f(1); }\n";
    EXPECT_EQ(test::targets_in(code), (test::Targets{"? main.cpp:1", "? main.cpp:4"}));
    const std::string more = "namespace a { void f(int); }\nusing a::f;\n"
                             "namespace a { void f(char*); }\nusing a::f;\n"
                             "void run() { f(1); }\n";
    EXPECT_EQ(test::targets_in(more), (test::Targets{"? main.cpp:1", "? main.cpp:3"}));
}

} // namespace
