#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

TEST(Resolve, CppInlineNamespaceMemberDoesNotLoseToEnclosingNamespace) {
    CodeGraph g;
    test::load(g,
               {{"lib.hpp", "namespace lib { void f(int); inline namespace v1 { void f(); } }\n"},
                {"main.cpp", "#include \"lib.hpp\"\nvoid run() { lib::f(); }\n"}});
    EXPECT_FALSE(has_edge(g, "main.cpp:run -calls[resolved]-> lib.hpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppInlineNamespaceEditInvalidatesDependents) {
    CodeGraph g;
    test::load(g, {{"lib.hpp", "namespace lib { void f(int); namespace v1 { void f(); } }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\nvoid run() { lib::f(); }\n"}});
    ASSERT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> lib.hpp:lib::f"));
    test::feed(g, "lib.hpp", "namespace lib { void f(int); inline namespace v1 { void f(); } }\n");
    g.settle();
    EXPECT_FALSE(has_edge(g, "main.cpp:run -calls[resolved]-> lib.hpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppInlineNamespaceReopenedAcrossFilesAndEdited) {
    CodeGraph g;
    test::load(g, {{"decl.hpp", "namespace lib { void f(int); inline namespace v1 {} }\n"},
                   {"more.hpp", "namespace lib { namespace v1 { void f(); } }\n"},
                   {"main.cpp", "#include \"decl.hpp\"\n#include \"more.hpp\"\n"
                                "void run() { lib::f(); }\n"}});
    EXPECT_FALSE(has_edge(g, "main.cpp:run -calls[resolved]-> decl.hpp:lib::f"))
        << test::reference_edges(g);
    test::feed(g, "decl.hpp", "namespace lib { void f(int); namespace v1 {} }\n");
    g.settle();
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> decl.hpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppNestedInlineNamespacesAndUnreachableDeclarations) {
    CodeGraph g;
    test::load(g, {{"lib.hpp", "namespace lib { void f(int); inline namespace v1 { inline "
                               "namespace v2 { void f(); } } }\n"},
                   {"unrelated.hpp", "namespace other { inline namespace v1 { void f(); } }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\nvoid run() { lib::f(); }\n"}});
    EXPECT_FALSE(has_edge(g, "main.cpp:run -calls[resolved]-> lib.hpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppInlineNamespaceDeclaredAfterUseIsNotVisible) {
    CodeGraph g;
    test::load(g, {{"main.cpp", "namespace lib { void f(int); }\n"
                                "void run() { lib::f(); }\n"
                                "namespace lib { inline namespace v1 { void f(); } }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppInlineNamespaceInUnincludedHeaderIsNotVisible) {
    CodeGraph g;
    test::load(g, {{"lib.hpp", "namespace lib { void f(int); }\n"},
                   {"unrelated.hpp", "namespace lib { inline namespace v1 { void f(); } }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\nvoid run() { lib::f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> lib.hpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppInlineNamespaceHeaderOverloadCompetesWithLocalOverload) {
    CodeGraph g;
    test::load(g, {{"lib.hpp", "namespace lib { inline namespace v1 { void f(); } }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\nnamespace lib { void f(int); }\n"
                                "void run() { lib::f(); }\n"}});
    EXPECT_FALSE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppQualifiedLocalDeclarationIgnoresUnincludedHeader) {
    CodeGraph g;
    test::load(g, {{"unrelated.hpp", "namespace lib { void f(); }\n"},
                   {"main.cpp", "namespace lib { void f(); }\nvoid run() { lib::f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppInlineNamespaceReopeningAddedAfterIndexing) {
    CodeGraph g;
    test::load(g, {{"decl.hpp", "namespace lib { void f(int); namespace v1 {} }\n"},
                   {"more.hpp", "namespace lib { namespace v1 { void f(); } }\n"},
                   {"main.cpp", "#include \"decl.hpp\"\n#include \"more.hpp\"\n"
                                "void run() { lib::f(); }\n"}});
    ASSERT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> decl.hpp:lib::f"));
    test::feed(g, "decl.hpp", "namespace lib { void f(int); inline namespace v1 {} }\n");
    g.settle();
    EXPECT_FALSE(has_edge(g, "main.cpp:run -calls[resolved]-> decl.hpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasBindsAtDeclarationNotUse) {
    CodeGraph g;
    test::load(g, {{"main.cpp", "namespace lib { void f() {} }\nnamespace fs = lib;\n"
                                "namespace app { namespace lib { void f() {} }\n"
                                "void run() { fs::f(); } }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:app::run -calls[resolved]-> main.cpp:lib::f"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:app::run -calls[resolved]-> main.cpp:app::lib::f"));
}

TEST(Resolve, CppNamespaceAliasChainBindsEarlierAlias) {
    CodeGraph g;
    test::load(g, {{"main.cpp", "namespace lib { void f() {} }\nnamespace a = lib;\n"
                                "namespace b = a;\nvoid run() { b::f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasChainIgnoresUseSiteAliasShadowing) {
    CodeGraph g;
    test::load(g, {{"main.cpp", "namespace lib { void f() {} }\n"
                                "namespace other { void f() {} }\n"
                                "namespace a = lib; namespace b = a;\n"
                                "namespace app { namespace lib = other;\n"
                                "void run() { b::f(); } }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:app::run -calls[resolved]-> main.cpp:lib::f"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:app::run -calls[resolved]-> main.cpp:other::f"));
}

TEST(Resolve, CppUnprovableNamespaceAliasDoesNotResolveUnrelatedNamespace) {
    CodeGraph g;
    test::load(g, {{"main.cpp", "namespace missing = absent;\n"
                                "namespace app { namespace missing { void f() {} }\n"
                                "void run() { missing::f(); } }\n"}});
    EXPECT_FALSE(has_edge(g, "main.cpp:app::run -calls[resolved]-> main.cpp:app::missing::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasConflictingHeadersIsNotResolved) {
    CodeGraph g;
    test::load(g, {{"a.hpp", "namespace a { void f() {} } namespace fs = a;\n"},
                   {"b.hpp", "namespace b { void f() {} } namespace fs = b;\n"},
                   {"main.cpp", "#include \"a.hpp\"\n#include \"b.hpp\"\n"
                                "void run() { fs::f(); }\n"}});
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls[resolved]")) << edge;
    }
}

TEST(Resolve, CppIncludedDirectiveFindsLaterCallerNamespaceMember) {
    CodeGraph g;
    test::load(g, {{"use.hpp", "using namespace a;\n"},
                   {"wrap.hpp", "#include \"use.hpp\"\n"},
                   {"main.cpp", "namespace a {}\n#include \"wrap.hpp\"\n"
                                "namespace a { void f() {} }\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> main.cpp:a::f"))
        << test::reference_edges(g);
}

// A using-directive names a namespace, but does not prove a type lookup by
// itself. Keep the alternatives when translation-unit lookup is incomplete.
TEST(Resolve, CppUsingNamespaceTypeLookupsStayConservative) {
    CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib::detail { class Store {}; }\n"},
                   {"wrapper.hpp", "#include \"store.hpp\"\n"},
                   {"unrelated.hpp", "namespace app { class Store {}; }\n"},
                   {"competing_wrapper.hpp", "#include \"unrelated.hpp\"\n"},
                   {"actual.cpp", "#include \"wrapper.hpp\"\n"
                                  "namespace { using namespace lib::detail;\n"
                                  "void actual(const Store&) {} }\n"},
                   {"unseen.cpp", "using namespace lib::detail;\n"
                                  "void unseen(const Store&) {}\n"},
                   {"late.cpp", "#include \"wrapper.hpp\"\n"
                                "namespace { void late(const Store&) {}\n"
                                "using namespace lib::detail; }\n"},
                   {"sibling.cpp", "#include \"wrapper.hpp\"\n"
                                   "namespace sibling { using namespace lib::detail; }\n"
                                   "void outside(const Store&) {}\n"},
                   {"competing.cpp", "#include \"wrapper.hpp\"\n"
                                     "#include \"competing_wrapper.hpp\"\n"
                                     "using namespace lib::detail; using namespace app;\n"
                                     "void competing(const Store&) {}\n"}});
    EXPECT_TRUE(
        has_edge(g, "actual.cpp:actual -references[resolved]-> store.hpp:lib::detail::Store"));
    for (const std::string_view from :
         {"unseen.cpp:unseen", "late.cpp:late", "sibling.cpp:outside", "competing.cpp:competing"}) {
        SCOPED_TRACE(from);
        EXPECT_TRUE(has_edge(
            g, std::string(from) +
                   " -references_candidate[heuristic of 2]-> store.hpp:lib::detail::Store"));
        EXPECT_TRUE(
            has_edge(g, std::string(from) +
                            " -references_candidate[heuristic of 2]-> unrelated.hpp:app::Store"));
    }
}

TEST(Resolve, CppSameFileUsingDirectiveResolvesAVisibleSignatureType) {
    CodeGraph g;
    test::load(g, {{"main.cpp", "namespace lib { class Store {}; }\n"
                                "namespace { using namespace lib;\n"
                                "void run(const Store&) {} }\n"},
                   {"independent.cpp", "namespace other { class Store {}; }\n"}});
    const std::string edge = "main.cpp:run -references[resolved]-> main.cpp:lib::Store";
    ASSERT_TRUE(has_edge(g, edge)) << testing::PrintToString(g.dump_edges());

    test::feed(g, "main.cpp",
               "namespace lib { class Store {}; }\n"
               "namespace { void run(const Store&) {}\n"
               "using namespace lib; }\n");
    g.settle();
    EXPECT_FALSE(has_edge(g, edge));
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references_candidate[heuristic of 2]-> "
                            "main.cpp:lib::Store"));
}

TEST(Resolve, CppSameFileUsingDirectiveRejectsIncompleteVisibility) {
    CodeGraph g;
    test::load(g, {{"late.cpp", "namespace lib { class Store {}; }\n"
                                "namespace { void run(const Store&) {}\n"
                                "using namespace lib; }\n"},
                   {"outside.cpp", "namespace lib { class Store {}; }\n"
                                   "namespace { using namespace lib; }\n"
                                   "void run(const Store&) {}\n"},
                   {"conditional.cpp", "namespace lib { class Store {}; }\n"
                                       "namespace {\n#if ENABLE\nusing namespace lib;\n"
                                       "#endif\nvoid run(const Store&) {} }\n"},
                   {"competing.cpp", "namespace lib { class Store {}; }\n"
                                     "namespace other { class Store {}; }\n"
                                     "namespace { using namespace lib; using namespace other;\n"
                                     "void run(const Store&) {} }\n"},
                   {"later_type.cpp", "namespace lib {}\n"
                                      "namespace { using namespace lib;\n"
                                      "void run(const Store&) {} }\n"
                                      "namespace lib { class Store {}; }\n"},
                   {"alias.cpp", "namespace lib { class Store {}; }\n"
                                 "namespace { using namespace lib;\n"
                                 "using Store = int;\nvoid run(const Store&) {} }\n"}});
    for (const std::string_view file : {"late.cpp", "outside.cpp", "conditional.cpp",
                                        "competing.cpp", "later_type.cpp", "alias.cpp"}) {
        SCOPED_TRACE(file);
        EXPECT_FALSE(has_edge(g, std::string(file) + ":run -references[resolved]-> " +
                                     std::string(file) + ":lib::Store"));
    }
}

TEST(Resolve, CppUsingDirectiveSeesIncludedHeadersOnly) {
    CodeGraph g;
    test::load(g, {{"lib.hpp", std::string(200, ' ') + "namespace lib { class Store {}; }\n"},
                   {"unseen.hpp", "namespace lib { class Store {}; }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\n"
                                "namespace { using namespace lib;\n"
                                "void run(const Store&) {} }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> lib.hpp:lib::Store"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:run -references[resolved]-> unseen.hpp:lib::Store"));

    CodeGraph late;
    test::load(late, {{"lib.hpp", "namespace lib { class Store {}; }\n"},
                      {"main.cpp", "namespace { using namespace lib;\n"
                                   "void run(const Store&) {} }\n"
                                   "#include \"lib.hpp\"\n"}});
    EXPECT_FALSE(has_edge(late, "main.cpp:run -references[resolved]-> lib.hpp:lib::Store"));

    CodeGraph transitive;
    test::load(transitive,
               {{"lib.hpp", std::string(200, ' ') + "namespace lib { class Store {}; }\n"},
                {"wrap.hpp", "#include \"lib.hpp\"\n"},
                {"main.cpp", "#include \"wrap.hpp\"\nusing namespace lib;\n"
                             "void run(const Store&) {}\n"},
                {"late.cpp", "using namespace lib;\nvoid run(const Store&) {}\n"
                             "#include \"wrap.hpp\"\n"}});
    EXPECT_TRUE(has_edge(transitive, "main.cpp:run -references[resolved]-> lib.hpp:lib::Store"))
        << test::reference_edges(transitive);
    EXPECT_FALSE(has_edge(transitive, "late.cpp:run -references[resolved]-> lib.hpp:lib::Store"));
}

TEST(Resolve, CppUsingDirectiveWithoutIncludedHeaderStaysUnresolved) {
    CodeGraph g;
    test::load(g, {{"unseen.hpp", "namespace lib { class Store {}; }\n"},
                   {"nested.hpp", "namespace other::lib { class Store {}; }\n"},
                   {"nested.cpp", "#include \"nested.hpp\"\nusing namespace lib;\n"
                                  "void run(const Store&) {}\n"},
                   {"same.cpp", "namespace other::lib { class Store {}; }\n"
                                "using namespace lib; void run(const Store&) {}\n"},
                   {"main.cpp", "namespace { using namespace lib;\n"
                                "void run(const Store&) {} }\n"}});
    EXPECT_FALSE(has_edge(g, "main.cpp:run -references[resolved]-> unseen.hpp:lib::Store"));
    EXPECT_FALSE(
        has_edge(g, "nested.cpp:run -references[resolved]-> nested.hpp:other::lib::Store"));
    EXPECT_FALSE(has_edge(g, "same.cpp:run -references[resolved]-> same.cpp:other::lib::Store"));

    CodeGraph shadow;
    test::load(shadow, {{"lib.hpp", "namespace lib {}\nnamespace other::lib { class Store {}; }\n"},
                        {"main.cpp", "#include \"lib.hpp\"\nusing namespace lib;\n"
                                     "void run(const Store&) {}\n"}});
    EXPECT_FALSE(
        has_edge(shadow, "main.cpp:run -references[resolved]-> lib.hpp:other::lib::Store"));
}

TEST(Resolve, CppTransitiveNamespaceDirectivesInIncludedHeaders) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace a { class Store {}; }\n"},
                   {"bridge.hpp", "#include \"base.hpp\"\nnamespace b { using namespace a; }\n"},
                   {"cycle.hpp", "#include \"bridge.hpp\"\nnamespace a { using namespace b; }\n"},
                   {"unseen.hpp", "namespace a { class Store {}; }\n"},
                   {"main.cpp", "#include \"cycle.hpp\"\nusing namespace b;\n"
                                "void run(const Store&) {}\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> base.hpp:a::Store"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:run -references[resolved]-> unseen.hpp:a::Store"));
}

TEST(Resolve, CppIncludedDirectiveCannotUseLaterSiblingAlias) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace lib { class Store {}; void f() {} }\n"},
                   {"alias.hpp", "namespace fs = lib;\n"},
                   {"use.hpp", "using namespace fs;\n"},
                   {"wrap.hpp", "#include \"base.hpp\"\n#include \"use.hpp\"\n"
                                "#include \"alias.hpp\"\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run(const Store&) { f(); }\n"}});
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls[resolved]") &&
                     edge.ends_with("base.hpp:lib::f"))
            << edge;
        EXPECT_FALSE(edge.starts_with("main.cpp:run -references[resolved]") &&
                     edge.ends_with("base.hpp:lib::Store"))
            << edge;
    }
}

TEST(Resolve, CppIncludedDirectiveCannotUseNestedSiblingAlias) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace lib { void f() {} }\n"},
                   {"alias.hpp", "namespace hidden { namespace fs = lib; }\n"},
                   {"use.hpp", "using namespace fs;\n"},
                   {"wrap.hpp", "#include \"base.hpp\"\n#include \"alias.hpp\"\n"
                                "#include \"use.hpp\"\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run() { f(); }\n"}});
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls[resolved]") &&
                     edge.ends_with("base.hpp:lib::f"))
            << edge;
    }
}

TEST(Resolve, CppIncludedDirectiveUsesAliasFromEarlierSiblingHeader) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace lib { class Store {}; void f() {} }\n"},
                   {"alias.hpp", "#include \"base.hpp\"\nnamespace fs = lib;\n"},
                   {"use.hpp", "using namespace fs;\n"},
                   {"wrap.hpp", "#include \"alias.hpp\"\n#include \"use.hpp\"\n"},
                   {"unseen.hpp", "namespace lib { class Store {}; void f() {} }\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run(const Store&) { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> base.hpp:lib::Store"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> base.hpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppIncludedDirectiveUsesHeaderNamespaceAlias) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace lib { class Store {}; void f() {} }\n"},
                   {"use.hpp", "#include \"base.hpp\"\nnamespace fs = lib;\nusing namespace fs;\n"},
                   {"wrap.hpp", "#include \"use.hpp\"\n"},
                   {"unseen.hpp", "namespace lib { class Store {}; void f() {} }\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run(const Store&) { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> base.hpp:lib::Store"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> base.hpp:lib::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppIncludedHeaderUsingDirectiveExposesType) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace a { class Store {}; }\n"},
                   {"use.hpp", "#include \"base.hpp\"\nusing namespace a;\n"},
                   {"wrap.hpp", "#include \"use.hpp\"\n"},
                   {"unseen.hpp", "namespace a { class Store {}; }\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\nvoid run(const Store&) {}\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> base.hpp:a::Store"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -references") &&
                     edge.ends_with("unseen.hpp:a::Store"))
            << edge;
    }
}

TEST(Resolve, CppTransitiveNamespaceDirectiveCallsAcrossIncludes) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace a { void f() {} }\n"},
                   {"bridge.hpp", "#include \"base.hpp\"\nnamespace b { using namespace a; }\n"},
                   {"use.hpp", "#include \"bridge.hpp\"\nusing namespace b;\n"},
                   {"main.cpp", "#include \"use.hpp\"\nvoid run() { f(); }\n"},
                   {"unseen.hpp", "namespace a { void f() {} }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> base.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls") && edge.ends_with("unseen.hpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppTransitiveDirectiveRespectsIncludeOrdering) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace a { void f() {} }\n"},
                   {"bridge.hpp", "namespace b { using namespace a; }\n"},
                   {"use.hpp", "using namespace b;\n"},
                   {"main.cpp", "#include \"base.hpp\"\n#include \"use.hpp\"\n"
                                "void before() { f(); }\n#include \"bridge.hpp\"\n"
                                "void after() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:after -calls[resolved]-> base.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:before -calls") && edge.ends_with("base.hpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppTransitiveDirectiveDoesNotSeeLaterIncludedDefinition) {
    CodeGraph g;
    test::load(g, {{"bridge.hpp", "namespace a { void anchor(); }\n"
                                  "namespace b { using namespace a; }\nusing namespace b;\n"},
                   {"late.hpp", "namespace a { void f() {} }\n"},
                   {"main.cpp", "#include \"bridge.hpp\"\nvoid before() { f(); }\n"
                                "#include \"late.hpp\"\nvoid after() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:after -calls[resolved]-> late.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:before -calls") && edge.ends_with("late.hpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppNestedHeaderDirectiveDoesNotAffectEarlierHeaderReference) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace a { void f() {} }\n"},
                   {"directive.hpp", "using namespace a;\n"},
                   {"wrap.hpp", "#include \"base.hpp\"\nvoid before() { f(); }\n"
                                "#include \"directive.hpp\"\nvoid after() { f(); }\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\n"}});
    EXPECT_TRUE(has_edge(g, "wrap.hpp:after -calls[resolved]-> base.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("wrap.hpp:before -calls") && edge.ends_with("base.hpp:a::f"))
            << edge;
    }
}

TEST(Resolve, CppTransitiveDirectiveSeesDeclarationBeforeDirectiveWithinHeader) {
    CodeGraph g;
    test::load(g, {{"base.hpp", "namespace a { void f() {} }\n"},
                   {"bridge.hpp", "#include \"base.hpp\"\nnamespace b { using namespace a; }\n"},
                   {"use.hpp", "using namespace b;\n#include \"bridge.hpp\"\n"},
                   {"main.cpp", "#include \"use.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> base.hpp:a::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppUsingStopsAtCyclicHeaderDeclaration) {
    CodeGraph g;
    test::load(g, {{"first.hpp", "#pragma once\nnamespace a { void f(); }\n"
                                 "#include \"wrap.hpp\"\nnamespace a { void f(int); }\n"},
                   {"use.hpp", "using a::f;\n"},
                   {"wrap.hpp", "#pragma once\n#include \"first.hpp\"\n#include \"use.hpp\"\n"},
                   {"main.cpp", "#include \"first.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> first.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls_candidate")) << edge;
    }
}

TEST(Resolve, CppUsingSeesCyclicEarlierSiblingDeclaration) {
    CodeGraph g;
    test::load(g,
               {{"before.hpp", "#pragma once\n#include \"wrap.hpp\"\nnamespace a { void f(); }\n"},
                {"use.hpp", "using a::f;\n"},
                {"wrap.hpp", "#pragma once\n#include \"before.hpp\"\n#include \"use.hpp\"\n"
                             "namespace a { void f(int); }\n"},
                {"main.cpp", "#include \"wrap.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> before.hpp:a::f"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("main.cpp:run -calls_candidate")) << edge;
    }
}

} // namespace
