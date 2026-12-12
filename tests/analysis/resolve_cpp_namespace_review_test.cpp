#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace {
using namespace ulsp::analysis;

TEST(Resolve, CppNamespaceVisibilityAtDirectiveAndReference) {
    graph::CodeGraph g;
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

// A directive in an included header changes the class signature the caller
// sees. The header's facts still look like `class Store {}`, so lookup must
// refuse certification using the extracted preprocessor-safety property.
TEST(Resolve, CppNamespaceLookupRejectsUnsafeIncludeClosure) {
    graph::CodeGraph g;
    test::load(g, {{"store.hpp", "#define Store Store_renamed\n"
                                 "namespace lib { class Store {}; }\n"},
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
    graph::CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; }\n"},
                   {"main.cpp", "namespace lib {}\nusing namespace lib;\n"
                                "#include \"store.hpp\"\nvoid run(const Store&) {}\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:run -references[resolved]-> store.hpp:lib::Store"),
              edges.end())
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceLookupIgnoresLaterLocalDeclaration) {
    graph::CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; }\n"},
                   {"local.cpp", "#include \"store.hpp\"\nnamespace { using namespace lib;\n"
                                 "void run(const Store&) {} }\nclass Store {};\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(
        std::ranges::find(edges, "local.cpp:run -references[resolved]-> store.hpp:lib::Store"),
        edges.end())
        << test::reference_edges(g);
}
} // namespace
