// Import resolution that needs project semantics beyond a plugin table: PHP
// `use` through composer.json PSR-4, and an installed plugin whose language id
// differs from its grammar id. JVM source-set resolution has its own file.
#include "analysis/parse/language_registry.hpp"
#include "engine/plugin/manifest.hpp"
#include "project.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

/// An installed plugin's id differs from its grammar's, and its imports use a
/// resolver table rather than one of the native families. The daemon builds a
/// registry like this from ulsp.lock; resolution must read that registry, not
/// the builtin one, and must not treat a plugin resolver as native.
parse::LanguageSpec snake_language_spec() {
    auto spec = test::language("python").spec();
    spec.language_id = "snake";
    spec.extensions = {".snake"};
    spec.imports.calls = {"import", "from"};
    spec.imports.resolvers.push_back({.kind = ulsp::plugin::ResolverKind::module,
                                      .separator = ".",
                                      .roots = {"vendor"},
                                      .suffixes = {},
                                      .callback = {}});
    return spec;
}

// PHP `use` names a class through composer's PSR-4 autoload map; the longest
// prefix wins, and a class no rule maps is external, not a guess.
TEST(Resolve, PhpUseResolvesThroughComposerPsr4) {
    CodeGraph g;
    test::load(g,
               {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": "src/",
                                           "Acme\\Billing\\": "billing/src/", "": "lib/"}}})"},
                {"src/Shapes/Circle.php", "<?php\nnamespace Acme\\Shapes;\nclass Circle {}\n"},
                {"billing/src/Invoice.php", "<?php\nnamespace Acme\\Billing;\nclass Invoice {}\n"},
                // What the shorter `Acme\` rule would pick: the longer prefix wins.
                {"src/Billing/Invoice.php", "<?php\nnamespace Acme\\Billing;\nclass Invoice {}\n"},
                {"index.php", "<?php\nuse Acme\\Shapes\\Circle;\nuse Acme\\Billing\\Invoice;\n"
                              "new Circle();\nnew Invoice();\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/Shapes/Circle.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> billing/src/Invoice.php"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> src/Billing/Invoice.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(
        g, "index.php -instantiates[resolved]-> src/Shapes/Circle.php:Acme\\Shapes::Circle"))
        << test::reference_edges(g);
}

TEST(Resolve, PhpClassAliasesBelongToTheirNamespaceSection) {
    for (const auto* imports : {
             "<?php namespace A { use Lib\\First as T; new T(); }"
             "namespace B { use Lib\\Second as T; new T(); }",
             "<?php namespace A; use Lib\\First as T; new T();"
             "namespace B; use Lib\\Second as T; new T();",
             "<?php namespace A { use Lib\\First as T; function first() { new T(); } }"
             "namespace A { use Lib\\Second as T; function second() { new T(); } }",
         }) {
        CodeGraph g;
        test::load(g, {{"composer.json", R"({"autoload":{"psr-4":{"Lib\\":"src/"}}})"},
                       {"src/First.php", "<?php namespace Lib; class First {}"},
                       {"src/Second.php", "<?php namespace Lib; class Second {}"},
                       {"use.php", imports}});
        const bool nested = std::string_view(imports).find("function") != std::string_view::npos;
        const auto first = nested ? "A::first" : "A";
        const auto second = nested ? "A::second" : "B";
        const auto edges = test::reference_edges(g);
        EXPECT_TRUE(has_edge(g, std::string("use.php:") + first +
                                    " -instantiates[resolved]-> src/First.php:Lib::First"))
            << edges;
        EXPECT_TRUE(has_edge(g, std::string("use.php:") + second +
                                    " -instantiates[resolved]-> src/Second.php:Lib::Second"))
            << edges;
    }
}

TEST(Resolve, PhpUseNoRuleMapsIsExternal) {
    CodeGraph g;
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": "src/"}}})"},
                   {"index.php", "<?php\nuse Vendor\\Lib\\Thing;\nnew Thing();\n"}});
    const auto stats = g.resolver().stats();
    EXPECT_EQ(stats.external, 1U);
    EXPECT_EQ(stats.parked, 0U);
}

// A rule whose directory is outside the workspace maps nothing, never the root.
TEST(Resolve, PhpPsr4OutsideTheWorkspaceMapsNothing) {
    CodeGraph g;
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": "/elsewhere/src/"}}})"},
                   {"Circle.php", "<?php\nclass Circle {}\n"},
                   {"index.php", "<?php\nuse Acme\\Circle;\n"}});
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> Circle.php"))
        << test::reference_edges(g);
}

// Sibling composer projects may map the same prefix: the importer's own wins.
TEST(Resolve, PhpPsr4IsTheImportersComposerProject) {
    CodeGraph g;
    test::load(g, {{"a/composer.json", R"({"autoload": {"psr-4": {"App\\": "src/"}}})"},
                   {"b/composer.json", R"({"autoload": {"psr-4": {"App\\": "src/"}}})"},
                   {"a/src/User.php", "<?php\nnamespace App;\nclass User {}\n"},
                   {"b/src/User.php", "<?php\nnamespace App;\nclass User {}\n"},
                   {"b/index.php", "<?php\nuse App\\User;\n"}});
    EXPECT_TRUE(has_edge(g, "b/index.php -imports[resolved]-> b/src/User.php"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "b/index.php -imports[resolved]-> a/src/User.php"))
        << test::reference_edges(g);
}

// `require 'lib\x.php'` is a path, even spelled with backslashes: never a
// PSR-4 class name.
TEST(Resolve, PhpRequireWithBackslashesIsAPath) {
    CodeGraph g;
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"": "src/"}}})"},
                   {"lib/x.php", "<?php\nfunction x() {}\n"},
                   {"index.php", "<?php\nrequire 'lib\\x.php';\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> lib/x.php"))
        << test::reference_edges(g);
}

// The workspace root is a valid PSR-4 directory, also spelled as its absolute
// path. A `use` (it binds a name) goes to PSR-4 only, a `require` (it binds
// none) to the file resolvers only: `use App\User` never takes `App/User.php`
// when composer says `src/`, `require 'bootstrap'` never takes a PSR-4 class.
TEST(Resolve, PhpRootMappingsAndImportForms) {
    CodeGraph g(test::kFixtureRoot);
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": ")" +
                                         std::string(test::kFixtureRoot) + R"(", "": "src/"}}})"},
                   {"Circle.php", "<?php\nnamespace Acme;\nclass Circle {}\n"},
                   {"src/bootstrap.php", "<?php\n"},
                   {"src/Cache.php", "<?php\nclass Cache {}\n"},
                   {"Cache.php", "<?php\nclass Cache {}\n"},
                   {"index.php", "<?php\nuse Acme\\Circle;\nuse Cache;\nrequire 'bootstrap';\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> Circle.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/Cache.php"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> Cache.php"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> src/bootstrap.php"))
        << test::reference_edges(g);
}

// `use A, B;` is two imports, each resolved on its own.
TEST(Resolve, PhpUseListsImportEachClass) {
    CodeGraph g;
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"App\\": "src/"}}})"},
                   {"src/A.php", "<?php\nnamespace App;\nclass A {}\n"},
                   {"src/B.php", "<?php\nnamespace App;\nclass B {}\n"},
                   {"index.php", "<?php\nuse App\\A, App\\B as Bee;\nnew A();\nnew Bee();\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/A.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/B.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -instantiates[resolved]-> src/B.php:App::B"))
        << test::reference_edges(g);
}

// A workspace rooted at `/`: an absolute PSR-4 directory is under it.
TEST(Resolve, PhpPsr4UnderARootWorkspace) {
    CodeGraph g("/");
    test::load(g, {{"composer.json", R"({"autoload": {"psr-4": {"Acme\\": "/src"}}})"},
                   {"src/Circle.php", "<?php\nnamespace Acme;\nclass Circle {}\n"},
                   {"index.php", "<?php\nuse Acme\\Circle;\n"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/Circle.php"))
        << test::reference_edges(g);
}

// PSR-4 autoloads classes: `use function` / `use const` are not class imports.
TEST(Resolve, PhpUseFunctionIsNotAClassImport) {
    CodeGraph g;
    test::load(g,
               {{"composer.json", R"({"autoload": {"psr-4": {"App\\": "src/"}}})"},
                {"src/format.php", "<?php\nnamespace App;\nfunction format() {}\n"},
                {"src/LIMIT.php", "<?php\nnamespace App;\nconst LIMIT = 1;\n"},
                {"index.php", "<?php\nuse function App\\format as fmt;\nuse const App\\LIMIT;\n"}});
    for (const auto& line : g.dump_edges()) {
        EXPECT_EQ(line.find("-imports"), std::string::npos) << line;
    }
}

TEST(Resolve, PhpPsr4MatchesAClassInsideABracketedNamespace) {
    CodeGraph g;
    test::load(g, {{"composer.json", R"({"autoload":{"psr-4":{"App\\":"src/"}}})"},
                   {"src/User.php", "<?php namespace App { class User {} }"},
                   {"index.php", "<?php use App\\User; new User();"}});
    EXPECT_TRUE(has_edge(g, "index.php -instantiates[resolved]-> src/User.php:App::User"))
        << test::reference_edges(g);
}

TEST(Resolve, PhpPsr4RequiresTheSemicolonNamespaceToMatch) {
    CodeGraph g;
    test::load(g, {{"composer.json", R"({"autoload":{"psr-4":{"App\\":"src/"}}})"},
                   {"src/User.php", "<?php namespace Other; class User {}"},
                   {"index.php", "<?php use App\\User; new User();"}});
    EXPECT_FALSE(has_edge(g, "index.php -imports[resolved]-> src/User.php"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("index.php -instantiates")) << edge;
    }
    test::load(g, {{"src/User.php", "<?php namespace Other; class User {} "
                                    "namespace App; class User {}"}});
    EXPECT_TRUE(has_edge(g, "index.php -imports[resolved]-> src/User.php"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "index.php -instantiates[resolved]-> src/User.php:App::User"))
        << test::reference_edges(g);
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
