#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace {
using namespace ulsp::analysis;

constexpr const char* kResolved = " -references[resolved]-> ";

bool has_resolution(const graph::CodeGraph& g, std::string_view from, std::string_view target) {
    const auto edges = g.dump_edges();
    const std::string edge = std::string(from) + kResolved + std::string(target);
    return std::ranges::find(edges, edge) != edges.end();
}

/// A later declaration of the same name must not retarget a reference that was
/// already bound through the using-directive. Only declarations visible at the
/// directive's position participate in the lookup.
TEST(Resolve, CppUsingDirectiveBindingIgnoresLaterDeclaration) {
    graph::CodeGraph g;
    test::load(g, {{"early.hpp", "namespace lib { class Store {}; }\n"},
                   {"late.hpp", "namespace lib { class Store {}; }\n"},
                   {"main.cpp", "#include \"early.hpp\"\n"
                                "using namespace lib;\n"
                                "void run(const Store&) {}\n"
                                "#include \"late.hpp\"\n"}});
    EXPECT_TRUE(has_resolution(g, "main.cpp:run", "early.hpp:lib::Store"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_resolution(g, "main.cpp:run", "late.hpp:lib::Store"))
        << test::reference_edges(g);
}

/// A using-directive inside a namespace applies only within that namespace's
/// declaration list. The same unqualified name outside it must stay unresolved.
TEST(Resolve, CppUsingDirectiveDoesNotEscapeItsScope) {
    graph::CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; }\n"},
                   {"main.cpp", "#include \"store.hpp\"\n"
                                "namespace inner { using namespace lib;\n"
                                "void inside(const Store&) {} }\n"
                                "void outside(const Store&) {}\n"}});
    EXPECT_TRUE(has_resolution(g, "main.cpp:inner::inside", "store.hpp:lib::Store"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_resolution(g, "main.cpp:outside", "store.hpp:lib::Store"))
        << test::reference_edges(g);
}

} // namespace
