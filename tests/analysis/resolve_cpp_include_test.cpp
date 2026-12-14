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

// A using-directive names a namespace; a class of that namespace reached
// through the include chain is certain. Keep the alternatives when the
// translation-unit lookup is incomplete or ambiguous.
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
    EXPECT_FALSE(has_edge(
        g, "actual.cpp:actual -references_candidate[heuristic of 2]-> unrelated.hpp:app::Store"));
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

// A global-scope using-directive sees the namespace of an included header,
// even though the header's export table holds no namespaced definitions and
// the same-file proof rejects any source containing '#'. Competing or absent
// includes keep every alternative, as above.
TEST(Resolve, CppGlobalScopeUsingDirectiveResolvesThroughInclude) {
    CodeGraph g;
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
    CodeGraph g;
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

TEST(Resolve, CppIncludedNamespaceVisibilityRegression) {
    CodeGraph g;
    test::load(g, {{"store.hpp", std::string(1024, '\n') +
                                     "\nnamespace lib { class Store { public: int size(); }; }\n"},
                   {"main.cpp", "#include \"store.hpp\"\nusing namespace lib;\n"
                                "void run(const Store&) {}\n"},
                   {"other.hpp", "namespace other { class Store {}; }\n"}});
    const std::string edge = "main.cpp:run -references[resolved]-> store.hpp:lib::Store";
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
    test::feed(g, "main.cpp",
               "namespace lib {}\nusing namespace lib;\n"
               "void run(const Store&) {}\n#include \"store.hpp\"\n");
    g.settle();
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
}

TEST(Resolve, CppLocalDeclarationShadowsIncludedNamespaceType) {
    CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; }\n"},
                   {"local.cpp", "#include \"store.hpp\"\nnamespace { using namespace lib;\n"
                                 "class Store {}; void run(const Store&) {} }\n"}});
    EXPECT_FALSE(has_edge(g, "local.cpp:run -references[resolved]-> store.hpp:lib::Store"))
        << test::reference_edges(g);
}

TEST(Resolve, CppReceiverProofDoesNotEscapeItsSignatureScope) {
    CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib { class Store { public: int size(); }; }\n"},
                   {"other.hpp", "namespace other { class Store { public: int size(); }; }\n"},
                   {"main.cpp", "#include \"store.hpp\"\nnamespace { using namespace lib;\n"
                                "int inside(const Store& s) { return s.size(); } }\n"
                                "int outside(const Store& s) { return s.size(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:inside -calls[heuristic]-> store.hpp:lib::Store::size"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:outside -calls[heuristic]-> store.hpp:lib::Store::size"))
        << test::reference_edges(g);
}

// A header `static` is internal to each translation unit that includes it:
// the includer binds, a file outside that include closure binds nothing.
TEST(Resolve, CppHeaderInternalLinkageRequiresIncludeClosure) {
    CodeGraph g;
    test::load(g, {{"helper.hpp", "namespace detail {\n"
                                  "static int helper() { return 1; }\n"
                                  "}\n"},
                   {"includer.cpp", "#include \"helper.hpp\"\n"
                                    "int included() { return detail::helper(); }\n"},
                   {"non_includer.cpp", "int outside() { return detail::helper(); }\n"}});
    const std::string target = "helper.hpp:detail::helper";
    EXPECT_TRUE(has_edge(g, "includer.cpp:included -calls[resolved]-> " + target))
        << test::reference_edges(g);
    const std::string prefix = "non_includer.cpp:outside";
    for (const std::string_view kind :
         {" -calls[resolved]-> ", " -calls_candidate[", " -calls[heuristic]-> "}) {
        EXPECT_FALSE(has_edge(g, prefix + std::string(kind) + target)) << test::reference_edges(g);
    }
}

} // namespace
