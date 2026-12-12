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

TEST(Resolve, CppNamespaceAliasResolvesDirectiveAndQualifiedCalls) {
    graph::CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib { class Store { static void static_size(); }; "
                                 "void free_fn(); }\n"
                                 "namespace app { struct Other { void free_fn(); }; }\n"},
                   {"main.cpp", "namespace lib {}\nnamespace app {}\nnamespace fs = lib;\n"
                                "#include \"store.hpp\"\n"
                                "void run() { fs::free_fn(); }\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:run -calls[resolved]-> store.hpp:lib::free_fn"),
              edges.end())
        << test::reference_edges(g);
    const auto unrelated = std::ranges::find_if(
        edges, [](const std::string& e) { return e.find("app::free_fn") != std::string::npos; });
    EXPECT_EQ(unrelated, edges.end()) << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliasThroughDirectiveResolvesType) {
    graph::CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib { class AliasOnly {}; }\n"},
                   {"main.cpp", "namespace lib {}\nnamespace fs = lib;\nusing namespace fs;\n"
                                "#include \"store.hpp\"\n"
                                "void run(const AliasOnly&) {}\n"}});
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "main.cpp:run -references[name_unique]-> "
                                       "store.hpp:lib::AliasOnly"),
              edges.end())
        << test::reference_edges(g);
}

} // namespace
