#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

TEST(Resolve, CppCrossFileNamespaceDefinitionHasFunctionNodeKind) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"client.hpp", "namespace client { void notify(); }\n"},
                   {"impl.cpp", "#include \"client.hpp\"\nvoid client::notify() {}\n"}});
    const auto node = g.node("impl.cpp", "client::notify");
    ASSERT_TRUE(node);
    EXPECT_EQ(g.sink().node(*node).kind, graph::NodeKind::function);
}

TEST(Resolve, CppUsingAcrossNestedSiblingPathsPreservesTranslationOrder) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"before.hpp", "namespace a { void f(); }\n"},
                   {"use.hpp", "using a::f;\n"},
                   {"later.hpp", "namespace a { void f(int) {} }\n"},
                   {"first.hpp", "#include \"before.hpp\"\n"},
                   {"second.hpp", "#include \"use.hpp\"\n"},
                   {"third.hpp", "#include \"later.hpp\"\n"},
                   {"wrap.hpp", "#include \"first.hpp\"\n#include \"second.hpp\"\n"
                                "#include \"third.hpp\"\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> before.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") && edge.ends_with("later.hpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppUsingInBranchCannotSeeLaterParentInclude) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"use.hpp", "using a::f;\n"},
                   {"branch.hpp", "#include \"use.hpp\"\n"},
                   {"late.hpp", "namespace a { void f() {} }\n"},
                   {"wrap.hpp", "#include \"branch.hpp\"\n#include \"late.hpp\"\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run() { f(); }\n"}});
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") && edge.ends_with("late.hpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppUsingLongCycleDoesNotBindLaterAncestorOverload) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"first.hpp", "#pragma once\nnamespace a { void f(); }\n"
                                 "#include \"middle.hpp\"\nnamespace a { void f(int) {} }\n"},
                   {"middle.hpp", "#pragma once\n#include \"last.hpp\"\n"},
                   {"last.hpp", "#pragma once\n#include \"first.hpp\"\nusing a::f;\n"},
                   {"main.cpp", "#include \"first.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> first.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_EQ(edge.find("main.cpp:run -calls_candidate"), std::string::npos) << edge;
    }
}

TEST(Resolve, CppUsingDeclarationThroughCyclicIncludes) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"first.hpp", "#pragma once\nnamespace a { void f() {} }\n"
                                 "#include \"second.hpp\"\n"},
                   {"second.hpp", "#pragma once\n#include \"first.hpp\"\nusing a::f;\n"},
                   {"main.cpp", "#include \"first.hpp\"\nnamespace a { void f(int) {} }\n"
                                "void run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> first.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") && edge.ends_with("main.cpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppUsingCycleDoesNotBindLaterAncestorDeclaration) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"first.hpp", "#pragma once\nnamespace a { void f(); }\n"
                                 "#include \"second.hpp\"\nnamespace a { void f(int) {} }\n"},
                   {"second.hpp", "#pragma once\n#include \"first.hpp\"\nusing a::f;\n"},
                   {"main.cpp", "#include \"first.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> first.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_EQ(edge.find("main.cpp:run -calls_candidate"), std::string::npos) << edge;
    }
}

TEST(Resolve, CppUsingBindsEarlierSiblingInsideIntermediateHeader) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"before.hpp", "namespace a { void f() {} }\n"},
                   {"after.hpp", "namespace a { void f(int) {} }\n"},
                   {"use.hpp", "using a::f;\n"},
                   {"wrap.hpp", "#include \"before.hpp\"\n#include \"use.hpp\"\n"
                                "#include \"after.hpp\"\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> before.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") && edge.ends_with("after.hpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppUsingDeclarationBindsEarlierSiblingIncludeOnly) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"before.hpp", "namespace a { void f() {} }\n"},
                   {"after.hpp", "namespace a { void f(int) {} }\n"},
                   {"use.hpp", "using a::f;\n"},
                   {"main.cpp", "#include \"before.hpp\"\n#include \"use.hpp\"\n"
                                "#include \"after.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> before.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") && edge.ends_with("after.hpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppUsingDeclarationRepeatedIncludeKeepsEarlierOverloads) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"use.hpp", "using a::f;\n"},
                   {"main.cpp", "namespace a { void f(long) {} }\n#include \"use.hpp\"\n"
                                "namespace a { void f(int) {} }\n#include \"use.hpp\"\n"
                                "void run() { f(1); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls_candidate[heuristic of 2]-> main.cpp:a::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppTransitiveUsingBindsPriorIntermediateHeaderDeclarations) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"use.hpp", "using a::f;\n"},
                   {"wrap.hpp", "namespace a { void f() {} }\n#include \"use.hpp\"\n"
                                "namespace a { void f(int) {} }\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> wrap.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_EQ(edge.find("main.cpp:run -calls_candidate"), std::string::npos) << edge;
    }
}

TEST(Resolve, CppTransitiveUsingDeclarationSeesPriorIncluderDeclarations) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"use.hpp", "using a::f;\n"},
                   {"wrap.hpp", "#include \"use.hpp\"\n"},
                   {"main.cpp", "namespace a { void f() {} }\n#include \"wrap.hpp\"\n"
                                "namespace a { void f(int) {} }\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_EQ(edge.find("main.cpp:run -calls_candidate"), std::string::npos) << edge;
    }
}

TEST(Resolve, CppUsingDeclarationSeesIncluderDeclarationsBeforeHeader) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"use.hpp", "using a::f;\n"},
                   {"main.cpp", "namespace a { void f() {} }\n#include \"use.hpp\"\n"
                                "namespace a { void f(int) {} }\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_EQ(edge.find("main.cpp:run -calls_candidate"), std::string::npos) << edge;
    }
}

TEST(Resolve, CppUsingDeclarationBindsOverloadsAtDeclaration) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"use.hpp", "namespace a { void f() {} }\nusing a::f;\n"},
                   {"main.cpp", "#include \"use.hpp\"\nnamespace a { void f(int) {} }\n"
                                "void run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> use.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") && edge.ends_with("main.cpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppUsingDeclarationBindsBeforeNestedInclude) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"base.hpp", "namespace a { void f() {} }\n"},
                   {"use.hpp", "#include \"base.hpp\"\nusing a::f;\n"},
                   {"wrap.hpp", "#include \"use.hpp\"\nnamespace a { void f(int) {} }\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> base.hpp:a::f"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:run -calls_candidate[heuristic of 2]-> wrap.hpp:a::f"));
}

TEST(Resolve, CppBlockUsingDeclarationShadowsOuterUsing) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace a { void f() {} }\nnamespace b { void f() {} }\n"
                                "using a::f;\nvoid run() { using b::f; f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:b::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppBlockUsingReachesLambdaAndNestedClass) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace a { void f() {} }\nnamespace b { void f() {} }\n"
                                "void run() { using a::f; auto l = [] { f(); };\n"
                                "struct Local { void method() { f(); } }; }\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:a::f")) << edges;
    EXPECT_EQ(edges.find("-calls_candidate[heuristic of 2]-> main.cpp:b::f"), std::string::npos)
        << edges;
    EXPECT_TRUE(has_edge(g, "main.cpp:run::Local::method -calls[resolved]-> main.cpp:a::f"))
        << edges;
}

TEST(Resolve, CppBlockUsingShadowingAndScopeInNestedBodies) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace a { void f() {} } namespace b { void f() {} }\n"
                                "void run() { using a::f; { using b::f;\n"
                                "auto l = [] { f(); }; struct Inner { void method() { f(); } }; }\n"
                                "struct Outer { void method() { f(); } }; }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:b::f"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:run::Inner::method -calls[resolved]-> main.cpp:b::f"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:run::Outer::method -calls[resolved]-> main.cpp:a::f"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:run::Outer::method -calls[resolved]-> main.cpp:b::f"));
}

TEST(Resolve, CppBlockUsingCannotEscapeToNestedBodyOutsideBlock) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace a { void f() {} } namespace b { void f() {} }\n"
                                "void run() { { using a::f; auto inside = [] { f(); }; }\n"
                                "auto outside = [] { f(); };\n"
                                "struct Outer { void method() { f(); } }; }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:a::f"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:run::Outer::method -calls[resolved]-> main.cpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run::Outer::method -calls") &&
                     edge.ends_with("main.cpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppNamespaceAliasInDirectiveAndQualifiedCall) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib.hpp", "namespace lib { class Store {}; void f() {} }\n"},
                   {"unseen.hpp", "namespace lib { class Store {}; void f() {} }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\nnamespace fs = lib;\n"
                                "using namespace fs;\nvoid run(const Store&) { fs::f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> lib.hpp:lib::Store"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> lib.hpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasFromIncludedHeaderAndNestedTarget) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"lib.hpp", "namespace lib { namespace inner { class Store {}; void f() {} } }\n"},
                {"alias.hpp", "#include \"lib.hpp\"\nnamespace fs = lib::inner;\n"},
                {"wrap.hpp", "#include \"alias.hpp\"\n"},
                {"main.cpp", "#include \"wrap.hpp\"\nusing namespace fs;\n"
                             "void run(const Store&) { fs::f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> lib.hpp:lib::inner::Store"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> lib.hpp:lib::inner::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasQualifiedPrefixAndScope) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib.hpp", "namespace lib { namespace inner { void f() {} } }\n"
                               "namespace other { namespace inner { void f() {} } }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\nnamespace fs = lib;\n"
                                "void outer() { fs::inner::f(); }\n"
                                "namespace scoped { namespace fs = other;\n"
                                "void inner() { fs::inner::f(); } }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:outer -calls[resolved]-> lib.hpp:lib::inner::f"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:scoped::inner -calls[resolved]-> lib.hpp:other::inner::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppUsingDirectiveExpandsNamespaceAliasPrefix) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib.hpp", "namespace lib { namespace inner { class Store {}; } }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\nnamespace fs = lib;\n"
                                "using namespace fs::inner;\nvoid run(const Store&) {}\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> lib.hpp:lib::inner::Store"))
        << test::reference_edges(g);
}

TEST(Resolve, CppIncludedScopedNamespaceAliasDoesNotEscape) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib.hpp", "namespace lib { void f() {} }\n"
                               "namespace hidden { namespace fs = lib; }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\nvoid run() { fs::f(); }\n"}});
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") && edge.ends_with("lib.hpp:lib::f"))
            << edge;
    }
}

TEST(Resolve, CppNamespaceDefinitionIsNotAnInstanceMember) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace client { void notify(); }\n"
                                "void client::notify() {}\n"
                                "struct Wrapper { int client; };\n"
                                "void run(Wrapper w) { w.client.notify(); }\n"}});
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") &&
                     edge.ends_with("main.cpp:client::notify"))
            << edge;
    }
}

TEST(Resolve, CppHeaderNamespaceOwnerIsNotAnInstanceMember) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"client.hpp", "namespace client { void notify(); }\n"},
                   {"main.cpp", "#include \"client.hpp\"\nvoid client::notify() {}\n"
                                "struct Wrapper { int client; };\n"
                                "void run(Wrapper w) { w.client.notify(); }\n"}});
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") &&
                     edge.ends_with("main.cpp:client::notify"))
            << edge;
    }
}

TEST(Resolve, CppNamespaceOwnerIsResolvedInDefinitionTranslationUnit) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"client.hpp", "namespace client { void notify(); }\n"},
                   {"impl.cpp", "#include \"client.hpp\"\nvoid client::notify() {}\n"},
                   {"caller.cpp", "struct Wrapper { int client; };\n"
                                  "void run(Wrapper w) { w.client.notify(); }\n"}});
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("caller.cpp:run -calls") &&
                     edge.ends_with("impl.cpp:client::notify"))
            << edge;
    }
}

TEST(Resolve, CppMemberUsingAndUsingEnumIntroduceNames) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "struct Base { void f() {} };\n"
                                "struct Derived : Base { using Base::f; };\n"
                                "enum class Color { red };\nusing enum Color;\n"
                                "void run(Derived d) { d.f(); auto c = red; }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:Base::f"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:run -reads[resolved]-> main.cpp:Color::red"))
        << test::reference_edges(g);
}

TEST(Resolve, CppIncludedMemberUsingAndBlockUsingEnum) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"defs.hpp", "struct Base { void f() {} };\n"
                                "struct Derived : Base { using Base::f; };\n"
                                "enum class Color { red };\n"},
                   {"main.cpp", "#include \"defs.hpp\"\nvoid inside(Derived d) {\n"
                                " { using enum Color; d.f(); auto x = red; }\n}\n"
                                "void outside() { auto x = red; }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:inside -calls[resolved]-> defs.hpp:Base::f"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:inside -reads[resolved]-> defs.hpp:Color::red"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:outside -reads[resolved]-> defs.hpp:Color::red"));
}

TEST(Resolve, CppUsingEnumDoesNotEscapeItsBlock) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"defs.hpp", "enum class Color { red };\n"},
                   {"main.cpp", "#include \"defs.hpp\"\n"
                                "void inside() { { using enum Color; auto x = red; } }\n"
                                "void outside() { auto x = red; }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:inside -reads[resolved]-> defs.hpp:Color::red"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:outside -reads") &&
                     edge.ends_with("defs.hpp:Color::red"))
            << edge;
    }
}

TEST(Resolve, CppUsingEnumWorksInReturnExpression) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"defs.hpp", "enum class Color { red };\n"},
                   {"main.cpp", "#include \"defs.hpp\"\nusing enum Color;\n"
                                "Color run() { return red; }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -reads[resolved]-> defs.hpp:Color::red"))
        << test::reference_edges(g);
}

TEST(Resolve, CppMemberUsingInsideNamespace) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"defs.hpp", "namespace lib { struct Base { void f() {} };\n"
                                "struct Derived : Base { using Base::f; }; }\n"},
                   {"main.cpp", "#include \"defs.hpp\"\n"
                                "void run(lib::Derived d) { d.f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> defs.hpp:lib::Base::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppConditionalStaticIsNotVisibleAcrossTranslationUnits) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"hidden.cpp", "#if 1\nstatic void hidden() {}\n"
                                  "void local() { hidden(); }\n#endif\n"},
                   {"caller.cpp", "void run() { hidden(); }\n"}});
    EXPECT_TRUE(has_edge(g, "hidden.cpp:local -calls[resolved]-> hidden.cpp:hidden"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "caller.cpp:run -calls[resolved]-> hidden.cpp:hidden"));
    EXPECT_FALSE(
        has_edge(g, "caller.cpp:run -calls_candidate[heuristic of 1]-> hidden.cpp:hidden"));
}

TEST(Resolve, CppHeaderStaticRequiresPriorTransitiveInclude) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"box.hpp", "namespace detail { static void helper() {} }\n"},
                   {"wrap.hpp", "#include \"box.hpp\"\n"},
                   {"included.cpp", "#include \"wrap.hpp\"\nvoid run() { detail::helper(); }\n"},
                   {"unseen.cpp", "void run() { detail::helper(); }\n"},
                   {"late.cpp", "void run() { detail::helper(); }\n#include \"box.hpp\"\n"}});
    EXPECT_TRUE(has_edge(g, "included.cpp:run -calls[resolved]-> box.hpp:detail::helper"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "unseen.cpp:run -calls[resolved]-> box.hpp:detail::helper"));
    EXPECT_FALSE(has_edge(g, "late.cpp:run -calls[resolved]-> box.hpp:detail::helper"));
}

TEST(Resolve, CppHeaderLinkageChangeInvalidatesReferences) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"box.hpp", "namespace detail { void helper() {} }\n"},
                   {"caller.cpp", "void run() { detail::helper(); }\n"}});
    const std::string edge =
        "caller.cpp:run -calls_candidate[heuristic of 1]-> box.hpp:detail::helper";
    ASSERT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
    test::feed(g, "box.hpp", "namespace detail { static void helper() {} }\n");
    g.settle();
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
    test::feed(g, "box.hpp", "namespace detail { void helper() {} }\n");
    g.settle();
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
}

TEST(Resolve, CppHeaderInternalOwnerMemberRequiresInclude) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"box.hpp", "namespace { struct Box { void run() {} }; }\n"},
                   {"wrap.hpp", "#include \"box.hpp\"\n"},
                   {"included.cpp", "#include \"wrap.hpp\"\nvoid use(Box b) { b.run(); }\n"},
                   {"unseen.cpp", "void use(Box b) { b.run(); }\n"},
                   {"late.cpp", "void use(Box b) { b.run(); }\n#include \"box.hpp\"\n"}});
    EXPECT_TRUE(has_edge(g, "included.cpp:use -calls[resolved]-> box.hpp:Box::run"))
        << test::reference_edges(g);
    for (const auto* file : {"unseen.cpp", "late.cpp"}) {
        for (const auto& edge : g.dump_edges()) {
            EXPECT_FALSE(edge.starts_with(std::string(file) + ":use -calls") &&
                         edge.ends_with("box.hpp:Box::run"))
                << edge;
        }
    }
}

/// With no compile_commands.json, a spec naming a directory finds the one
/// header whose path ends in it; a bare name or two such headers find none.
TEST(Resolve, CppIncludeFindsTheOneHeaderEndingInItsPath) {
    const auto imports = [](const std::map<std::string, std::string>& extra) {
        std::map<std::string, std::string> files{
            {"lib/include/lib/core/error.hpp", "class Error {};\n"},
            {"lib/src/run.cpp", "#include \"lib/core/error.hpp\"\n"},
            {"lib/src/bare.cpp", "#include \"error.hpp\"\n"}};
        files.insert(extra.begin(), extra.end());
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        return test::reference_edges(g);
    };
    EXPECT_EQ(imports({}), "lib/src/run.cpp -imports[resolved]-> lib/include/lib/core/error.hpp\n");
    EXPECT_EQ(imports({{"old/include/lib/core/error.hpp", "class Error {};\n"}}), "");
}

} // namespace
