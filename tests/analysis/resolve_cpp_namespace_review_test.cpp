#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace {
using namespace ulsp::analysis;

TEST(Resolve, CppNamespaceVisibilityAtDirectiveAndReference) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; }\n"},
                   {"main.cpp", "namespace lib {}\nusing namespace lib;\n"
                                "#include \"store.hpp\"\nvoid run(const Store&) {}\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:run -references[resolved]-> store.hpp:lib::Store"),
              edges.end())
        << test::reference_edges(g);
    test::feed(g, "main.cpp",
               "using namespace lib;\n#include \"store.hpp\"\n"
               "void run(const Store&) {}\n");
    g.settle();
    auto without_namespace = g.dump_edges();
    EXPECT_EQ(std::ranges::find(without_namespace,
                                "main.cpp:run -references[resolved]-> store.hpp:lib::Store"),
              without_namespace.end());
    test::feed(g, "main.cpp",
               "namespace lib {}\nusing namespace lib;\n"
               "void run(const Store&) {}\n#include \"store.hpp\"\n");
    g.settle();
    auto late_include = g.dump_edges();
    EXPECT_EQ(std::ranges::find(late_include,
                                "main.cpp:run -references[resolved]-> store.hpp:lib::Store"),
              late_include.end());
}

// Reading a header once is not a directive that can change what it declares.
TEST(Resolve, CppNamespaceLookupCertifiesGuardedIncludeClosure) {
    const std::string store = "namespace lib { class Store {}; }\n";
    for (const auto& header : {"#pragma once\n" + store,
                               "#ifndef STORE_HPP\n#define STORE_HPP\n" + store + "#endif\n"}) {
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"store.hpp", header},
                       {"main.cpp", "#include \"store.hpp\"\n#include \"store.hpp\"\n"
                                    "using namespace lib;\nvoid run(const Store&) {}\n"}});
        const auto edges = g.dump_edges();
        EXPECT_NE(
            std::ranges::find(edges, "main.cpp:run -references[resolved]-> store.hpp:lib::Store"),
            edges.end())
            << header << test::reference_edges(g);
    }
}

TEST(Resolve, CppNamespaceLookupIgnoresLaterLocalDeclaration) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; }\n"},
                   {"local.cpp", "#include \"store.hpp\"\nnamespace { using namespace lib;\n"
                                 "void run(const Store&) {} }\nclass Store {};\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(
        std::ranges::find(edges, "local.cpp:run -references[resolved]-> store.hpp:lib::Store"),
        edges.end())
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasResolvesDirectiveAndQualifiedCalls) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"store.hpp", "namespace lib { class Store { static void static_size(); }; "
                                 "void free_fn(); }\n"
                                 "namespace app { void free_fn(); }\n"},
                   {"main.cpp", "namespace lib {}\nnamespace app {}\nnamespace fs = lib;\n"
                                "#include \"store.hpp\"\n"
                                "void run() { fs::free_fn(); }\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:run -calls[resolved]-> store.hpp:lib::free_fn"),
              edges.end())
        << test::reference_edges(g);
    const auto unrelated = std::ranges::find_if(edges, [](const std::string& e) {
        return e.starts_with("main.cpp:run -calls[") && e.ends_with("-> store.hpp:app::free_fn");
    });
    EXPECT_EQ(unrelated, edges.end()) << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasTargetUsesDeclarationScope) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace lib { void f(); }\n"
                                "namespace other { void f(); }\n"
                                "namespace fs = lib;\n"
                                "namespace app { namespace lib = other;\n"
                                "void run() { fs::f(); } }\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:app::run -calls[resolved]-> main.cpp:lib::f"),
              edges.end())
        << test::reference_edges(g);
    const auto wrong = std::ranges::find_if(edges, [](const std::string& e) {
        return e.starts_with("main.cpp:app::run -calls[") && e.ends_with("-> main.cpp:other::f");
    });
    EXPECT_EQ(wrong, edges.end()) << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasIgnoresNamespaceShadowAtUse) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace lib { void f(); }\n"
                                "namespace fs = lib;\n"
                                "namespace app { namespace lib { void f(); }\n"
                                "void run() { fs::f(); } }\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:app::run -calls[resolved]-> main.cpp:lib::f"),
              edges.end())
        << test::reference_edges(g);
    EXPECT_EQ(std::ranges::find_if(edges,
                                   [](const std::string& edge) {
                                       return edge.starts_with("main.cpp:app::run -calls[") &&
                                              edge.ends_with("-> main.cpp:app::lib::f");
                                   }),
              edges.end())
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasChainAcrossNamespacesUsesTargetScope) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace base { namespace lib { void f(); }\n"
                                "namespace inner = lib; }\n"
                                "namespace app { namespace fs = base::inner;\n"
                                "namespace lib { void f(); }\n"
                                "void run() { fs::f(); } }\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(
        std::ranges::find(edges, "main.cpp:app::run -calls[resolved]-> main.cpp:base::lib::f"),
        edges.end())
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasThroughDirectiveResolvesType) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"store.hpp", "namespace lib { class AliasOnly {}; }\n"},
                   {"main.cpp", "namespace lib {}\nnamespace fs = lib;\nusing namespace fs;\n"
                                "#include \"store.hpp\"\n"
                                "void run(const AliasOnly&) {}\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:run -references[resolved]-> "
                                       "store.hpp:lib::AliasOnly"),
              edges.end())
        << test::reference_edges(g);
}

TEST(Resolve, CppAliasQualifiedTargetBindsNearestNamespace) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace one { void f(); } namespace two { void f(); }\n"
                                "namespace base { namespace inner = one; }\n"
                                "namespace app { namespace base { namespace inner = two; }\n"
                                "namespace fs = base::inner; void run() { fs::f(); } }\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:app::run -calls[resolved]-> main.cpp:two::f"),
              edges.end())
        << test::reference_edges(g);
}

TEST(Resolve, CppAliasVisibleInReopenedNamespaceOnlyAfterDeclaration) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace lib { void f(); }\n"
                                "namespace app { void before() { fs::f(); } }\n"
                                "namespace app { namespace fs = lib; }\n"
                                "namespace app { void after() { fs::f(); } }\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:app::after -calls[resolved]-> main.cpp:lib::f"),
              edges.end())
        << test::reference_edges(g);
    EXPECT_EQ(std::ranges::find(edges, "main.cpp:app::before -calls[resolved]-> main.cpp:lib::f"),
              edges.end())
        << test::reference_edges(g);
}

TEST(Resolve, CppQualifiedAliasChainBindsAliasQualifierInDeclarationScope) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.cpp", "namespace wrong { namespace inner { void f(); } }\n"
                                "namespace right { namespace inner { void f(); } }\n"
                                "namespace base = wrong;\n"
                                "namespace app { namespace base = right;\n"
                                "namespace fs = base::inner; void run() { fs::f(); } }\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(
        std::ranges::find(edges, "main.cpp:app::run -calls[resolved]-> main.cpp:right::inner::f"),
        edges.end())
        << test::reference_edges(g);
    EXPECT_EQ(
        std::ranges::find(edges, "main.cpp:app::run -calls[resolved]-> main.cpp:wrong::inner::f"),
        edges.end())
        << test::reference_edges(g);
}

// A directive in an included header changes the type the caller sees.
// Lookup must not certify the edge to the distinct unexpanded declaration.
TEST(Resolve, CppNamespaceLookupRejectsUnsafeIncludeClosure) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; class Store_renamed {}; }\n"
                                 "#define Store Store_renamed\n"},
                   {"main.cpp", "namespace lib {}\nusing namespace lib;\n"
                                "#include \"store.hpp\"\nvoid run(const Store&) {}\n"}});
    const auto edges = g.dump_edges();
    EXPECT_EQ(std::ranges::find(edges, "main.cpp:run -references[resolved]-> store.hpp:lib::Store"),
              edges.end())
        << test::reference_edges(g);
}

// The equivalent transparent include stays certifiable: no directive other
// than the plain #include the resolver already walks.
TEST(Resolve, CppNamespaceLookupCertifiesSafeIncludeClosure) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; }\n"},
                   {"main.cpp", "namespace lib {}\nusing namespace lib;\n"
                                "#include \"store.hpp\"\nvoid run(const Store&) {}\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:run -references[resolved]-> store.hpp:lib::Store"),
              edges.end())
        << test::reference_edges(g);
}

} // namespace
