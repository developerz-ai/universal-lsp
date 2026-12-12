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
    for (const std::string_view from : {"actual.cpp:actual", "unseen.cpp:unseen", "late.cpp:late",
                                        "sibling.cpp:outside", "competing.cpp:competing"}) {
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

TEST(Resolve, CppConditionalStaticIsNotVisibleAcrossTranslationUnits) {
    CodeGraph g;
    test::load(g, {{"hidden.cpp", "#if 1\nstatic void hidden() {}\n#endif\n"
                                  "void local() { hidden(); }\n"},
                   {"caller.cpp", "void run() { hidden(); }\n"}});
    EXPECT_TRUE(has_edge(g, "hidden.cpp:local -calls[resolved]-> hidden.cpp:hidden"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "caller.cpp:run -calls[resolved]-> hidden.cpp:hidden"));
    EXPECT_FALSE(
        has_edge(g, "caller.cpp:run -calls_candidate[heuristic of 1]-> hidden.cpp:hidden"));
}

} // namespace
