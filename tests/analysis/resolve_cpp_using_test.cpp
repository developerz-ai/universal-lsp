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

TEST(Resolve, CppUsingDirectiveSeesIncludedHeadersOnly) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib.hpp", std::string(200, ' ') + "namespace lib { class Store {}; }\n"},
                   {"unseen.hpp", "namespace lib { class Store {}; }\n"},
                   {"main.cpp", "#include \"lib.hpp\"\n"
                                "namespace { using namespace lib;\n"
                                "void run(const Store&) {} }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> lib.hpp:lib::Store"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:run -references[resolved]-> unseen.hpp:lib::Store"));

    CodeGraph late{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(late, {{"lib.hpp", "namespace lib { class Store {}; }\n"},
                      {"main.cpp", "namespace { using namespace lib;\n"
                                   "void run(const Store&) {} }\n"
                                   "#include \"lib.hpp\"\n"}});
    EXPECT_FALSE(has_edge(late, "main.cpp:run -references[resolved]-> lib.hpp:lib::Store"));

    CodeGraph transitive{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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

    CodeGraph shadow{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(shadow, {{"lib.hpp", "namespace lib {}\nnamespace other::lib { class Store {}; }\n"},
                        {"main.cpp", "#include \"lib.hpp\"\nusing namespace lib;\n"
                                     "void run(const Store&) {}\n"}});
    EXPECT_FALSE(
        has_edge(shadow, "main.cpp:run -references[resolved]-> lib.hpp:other::lib::Store"));
}

TEST(Resolve, CppTransitiveNamespaceDirectivesInIncludedHeaders) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"base.hpp", "namespace a { void f() {} }\n"},
                   {"bridge.hpp", "namespace b { using namespace a; }\n"},
                   {"use.hpp", "namespace b {}\nusing namespace b;\n"},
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"base.hpp", "namespace a { void f() {} }\n"},
                   {"bridge.hpp", "#include \"base.hpp\"\nnamespace b { using namespace a; }\n"},
                   {"use.hpp", "namespace b {}\nusing namespace b;\n#include \"bridge.hpp\"\n"},
                   {"main.cpp", "#include \"use.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -calls[resolved]-> base.hpp:a::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppUsingStopsAtCyclicHeaderDeclaration) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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

// A global-scope using-directive sees the namespace of an included header,
// even though the header's export table holds no namespaced definitions and
// the same-file proof rejects any source containing '#'. Competing or absent
// includes keep every alternative, as above.
TEST(Resolve, CppGlobalScopeUsingDirectiveResolvesThroughInclude) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"widget.hpp", "namespace app {\n"
                                  "class Widget { public: int size() const { return 0; } };\n"
                                  "}\n"},
                   {"other.hpp", "namespace other { class Widget {}; }\n"},
                   {"use.cpp", "#include \"widget.hpp\"\n"
                               "using namespace app;\n"
                               "int measure(const Widget& w) { return w.size(); }\n"},
                   {"no_include.cpp", "using namespace app;\n"
                                      "int measure(const Widget& w) { return 0; }\n"}});
    EXPECT_TRUE(has_edge(g, "use.cpp:measure -references[resolved]-> widget.hpp:app::Widget"))
        << testing::PrintToString(g.dump_edges());
    EXPECT_FALSE(has_edge(g, "use.cpp:measure -references_candidate[heuristic of 2]-> "
                             "other.hpp:other::Widget"));
    EXPECT_FALSE(has_edge(g, "no_include.cpp:measure -references[resolved]-> "
                             "widget.hpp:app::Widget"));
}

TEST(Resolve, CppIncludedNamespaceDoesNotOverrideLocalOrLateInclude) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"widget.hpp", "namespace app { class Widget {}; }\n"},
                   {"local.cpp", "#include \"widget.hpp\"\nusing namespace app;\n"
                                 "class Widget {}; void local(Widget&) {}\n"},
                   {"late_include.cpp", "namespace app {} class Widget {};\n"
                                        "using namespace app; void early(Widget&) {}\n"
                                        "#include \"widget.hpp\"\n"},
                   {"late_only.cpp", "namespace app {}\n"
                                     "using namespace app; void early(Widget&) {}\n"
                                     "#include \"widget.hpp\"\n"}});
    for (const auto* source :
         {"local.cpp:local", "late_include.cpp:early", "late_only.cpp:early"}) {
        EXPECT_FALSE(
            has_edge(g, std::string(source) + " -references[resolved]-> widget.hpp:app::Widget"))
            << test::reference_edges(g);
    }
    EXPECT_TRUE(
        has_edge(g, "late_include.cpp:early -references[resolved]-> late_include.cpp:Widget"))
        << test::reference_edges(g);
}

// The two above without `namespace b {}`: the directive names nothing yet,
// which is ill-formed, so it proves nothing either.
TEST(Resolve, CppDirectiveBeforeItsNamespaceIsNotCertain) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"base.hpp", "namespace a { void f() {} }\n"},
                   {"bridge.hpp", "#include \"base.hpp\"\nnamespace b { using namespace a; }\n"},
                   {"use.hpp", "using namespace b;\n"},
                   {"nested.hpp", "using namespace b;\n#include \"bridge.hpp\"\n"},
                   {"siblings.cpp", "#include \"use.hpp\"\n#include \"bridge.hpp\"\n"
                                    "void run() { f(); }\n"},
                   {"nested.cpp", "#include \"nested.hpp\"\nvoid run() { f(); }\n"}});
    EXPECT_FALSE(has_edge(g, "siblings.cpp:run -calls[resolved]-> base.hpp:a::f"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "nested.cpp:run -calls[resolved]-> base.hpp:a::f"));
}

// Only what is declared before the reference takes part in its lookup.
TEST(Resolve, CppUsingDirectiveBindingIgnoresLaterDeclaration) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"early.hpp", "namespace lib { class Store {}; }\n"},
                   {"late.hpp", "namespace lib { class Store {}; }\n"},
                   {"main.cpp", "#include \"early.hpp\"\n"
                                "using namespace lib;\n"
                                "void run(const Store&) {}\n"
                                "#include \"late.hpp\"\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references[resolved]-> early.hpp:lib::Store"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:run -references[resolved]-> late.hpp:lib::Store"))
        << test::reference_edges(g);
}

TEST(Resolve, CppUsingDirectiveDoesNotEscapeItsScope) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; }\n"},
                   {"main.cpp", "#include \"store.hpp\"\n"
                                "namespace inner { using namespace lib;\n"
                                "void inside(const Store&) {} }\n"
                                "void outside(const Store&) {}\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:inner::inside -references[resolved]-> store.hpp:lib::Store"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:outside -references[resolved]-> store.hpp:lib::Store"))
        << test::reference_edges(g);
}

} // namespace
