// Installed-plugin resolution: a plugin language id differs from its grammar
// id and its imports use a resolver table. Split from resolve_imports_test.cpp
// by responsibility; each file stays one read (max-file-loc guard).
#include "analysis/parse/language_registry.hpp"
#include "engine/plugin/compile_rules.hpp"
#include "project.hpp"
#include "support.hpp"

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

// An installed plugin's id differs from its grammar's, and its imports use a
// resolver table rather than one of the native families. The daemon builds a
// registry like this from ulsp.lock; resolution must read that registry, not
// the builtin one, and must not treat a plugin resolver as native.
parse::LanguageSpec snake_language_spec() {
    auto spec = test::language("python").spec();
    spec.language_id = "snake";
    spec.extensions = {".snake"};
    spec.imports.calls = {"import", "from"};
    spec.imports.resolvers.push_back(
        {.kind = plugin::ResolverKind::module, .separator = ".", .roots = {"vendor"}});
    return spec;
}

TEST(Resolve, RegistryLanguageWithDistinctIdUsesItsPluginResolver) {
    const parse::LanguageRegistry registry({snake_language_spec()});
    ASSERT_NE(registry.find("snake"), nullptr);

    CodeGraph g;
    g.set_language_registry(&registry);
    test::load(g,
               {{"vendor/provider.py", "class Provider: pass"}, {"main.snake", "import provider"}});

    // Without the installed registry the import sees no language and is
    // external; with it, the plugin's module resolver finds the file.
    EXPECT_TRUE(has_edge(g, "main.snake -imports[resolved]-> vendor/provider.py"))
        << test::reference_edges(g);
}

TEST(Resolve, NoRegistryKeepsTheBuiltinResolution) {
    CodeGraph g;
    test::load(g, {{"main.py", "import json"}});
    const auto edges = g.dump_edges();
    EXPECT_TRUE(std::ranges::any_of(edges, [](const std::string& edge) {
        return edge.starts_with("main.py -imports");
    })) << test::reference_edges(g);
}

} // namespace
