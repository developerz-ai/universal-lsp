// FileFacts behaviour the goldens do not pin by name: qualification, enclosing
// definitions, flags, the literal hook, skip and cancellation.
#include "../../analysis/src/resolve/cpp_namespace_lookup.hpp"
#include "analysis/extract/file_facts.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using extract::kNone;
using test::extract;
using test::find_def;

TEST(FileFacts, CppInlineNamespaceDescendantsDoNotPopulateStaticParameterSignatures) {
    for (const auto source :
         {"inline namespace v1 { void f(int); struct C { void m(double); }; }",
          "inline namespace v1 { void f(double); struct C { void m(int); }; }"}) {
        const auto facts = extract("cpp", source);
        const auto ns = find_def(facts, "v1");
        const auto f = find_def(facts, "v1::f");
        const auto m = find_def(facts, "v1::C::m");
        ASSERT_NE(ns, kNone);
        ASSERT_NE(f, kNone);
        ASSERT_NE(m, kNone);
        EXPECT_EQ(facts.static_parameters(ns), "inline namespace");
        EXPECT_TRUE(facts.static_parameters(f).empty());
        EXPECT_TRUE(facts.static_parameters(m).empty());
    }
}

TEST(FileFacts, ConditionalStaticFunctionsHaveFileLinkageOnlyAtNamespaceScope) {
    const auto f = extract("cpp", R"cpp(
#if A
static void top() {}
#else
namespace n {
#if B
static void nested() {}
#endif
struct C {
#if B
static void member() {}
#endif
};
}
#endif
)cpp");
    for (const auto name : {"top", "n::nested"}) {
        const auto def = find_def(f, name);
        ASSERT_NE(def, kNone) << name;
        EXPECT_EQ(f.defs.visibility[def], extract::Visibility::file) << name;
    }
    const auto member = find_def(f, "n::C::member");
    ASSERT_NE(member, kNone);
    EXPECT_NE(f.defs.visibility[member], extract::Visibility::file);
}

TEST(FileFacts, CppNamespaceDirectivesAreNotFileIncludes) {
    constexpr std::string_view source = "#include \"algo_support.hpp\"\n"
                                        "namespace {\nusing namespace graph_lite::internal;\n"
                                        "int rank(const Store& store);\n}\n"
                                        "namespace sibling { using namespace other; }\n";
    const auto f = extract("cpp", source);
    ASSERT_EQ(f.imports.size(), 1U);
    EXPECT_EQ(f.str(f.imports.spec[0]), "algo_support.hpp");
    ASSERT_EQ(f.namespace_directives.size(), 2U);
    EXPECT_EQ(f.str(f.namespace_directives.name[0]), "graph_lite::internal");
    const auto at = f.namespace_directives.statement[0];
    const auto scope = f.namespace_directives.scope[0];
    EXPECT_EQ(source.substr(at.begin, at.end - at.begin), "using namespace graph_lite::internal;");
    EXPECT_EQ(source.substr(scope.begin, scope.end - scope.begin),
              "{\nusing namespace graph_lite::internal;\nint rank(const Store& store);\n}");
    EXPECT_EQ(f.str(f.namespace_directives.name[1]), "other");
    EXPECT_LT(scope.end, f.namespace_directives.scope[1].begin);
}

TEST(FileFacts, CppNamespaceAliasesAreSeparateFromDirectives) {
    constexpr std::string_view source = "namespace lib { class Store {}; }\n"
                                        "namespace outer {\n"
                                        "namespace fs = lib;\n"
                                        "using namespace fs;\n"
                                        "void run(const Store&) {}\n"
                                        "}\nvoid after() {}\n";
    const auto f = extract("cpp", source);
    EXPECT_EQ(f.imports.size(), 0U);
    ASSERT_EQ(f.namespace_directives.size(), 1U);
    EXPECT_EQ(f.str(f.namespace_directives.name[0]), "fs");
    ASSERT_EQ(f.namespace_aliases.size(), 1U);
    EXPECT_EQ(f.str(f.namespace_aliases.name[0]), "fs");
    EXPECT_EQ(f.str(f.namespace_aliases.target[0]), "lib");
    const auto at = f.namespace_aliases.statement[0];
    EXPECT_EQ(source.substr(at.begin, at.end - at.begin), "namespace fs = lib;");
    const auto scope = f.namespace_aliases.scope[0];
    EXPECT_EQ(source.substr(scope.begin, scope.end - scope.begin),
              "{\nnamespace fs = lib;\nusing namespace fs;\nvoid run(const Store&) {}\n}");
    const auto aliases = resolve::cpp_alias_index(f);
    EXPECT_EQ(resolve::cpp_local_namespace_alias(aliases, f, "fs", extract::Span{at.end, at.end}),
              "lib");
    EXPECT_EQ(resolve::cpp_local_namespace_alias(aliases, f, "fs", extract::Span{0, 0}), "");
    const auto after = static_cast<std::uint32_t>(source.find("void after"));
    EXPECT_EQ(resolve::cpp_local_namespace_alias(aliases, f, "fs", extract::Span{after, after}),
              "");
}

TEST(FileFacts, CppDeeplyNestedBlocksDoNotExhaustStack) {
    std::string source = "void run() {\n";
    for (int i = 0; i < 6000; ++i) {
        source += "{\n";
    }
    source += "namespace fs = lib;\n";
    for (int i = 0; i < 6000; ++i) {
        source += "}\n";
    }
    source += "}\n";
    const auto f = extract("cpp", source);
    ASSERT_EQ(f.namespace_aliases.size(), 1U);
    EXPECT_EQ(f.str(f.namespace_aliases.name[0]), "fs");
}

TEST(FileFacts, QualifiesNestedDefinitionsAndLinksParents) {
    const auto f = extract(
        "python", "class A:\n    def run(self):\n        helper()\n\ndef helper():\n    pass\n");
    const auto run = find_def(f, "A.run");
    ASSERT_NE(run, kNone);
    EXPECT_EQ(f.str(f.defs.qualified_name[f.defs.parent[run]]), "A");
    EXPECT_EQ(f.defs.parent[find_def(f, "helper")], kNone);
    ASSERT_EQ(f.refs.size(), 1U);
    EXPECT_EQ(f.str(f.refs.name[0]), "helper");
    EXPECT_EQ(f.refs.context[0], extract::RefContext::call);
    EXPECT_EQ(f.refs.enclosing[0], run);
}

TEST(FileFacts, ExplicitQualifierNamesGoMethodsByReceiver) {
    const auto f = extract("go", "package p\ntype T struct{}\nfunc (t *T) Run() {}\n");
    const auto run = find_def(f, "T.Run");
    ASSERT_NE(run, kNone);
    EXPECT_EQ(f.defs.kind[run], extract::DefKind::method);
    EXPECT_EQ(f.defs.visibility[run], extract::Visibility::public_);
}

TEST(FileFacts, OrdinalsSeparateSameNameSiblings) {
    const auto f = extract("javascript", "function f() {}\nfunction f() {}\n");
    ASSERT_EQ(f.defs.size(), 2U);
    EXPECT_EQ(f.defs.ordinal[0], 0U);
    EXPECT_EQ(f.defs.ordinal[1], 1U);
}

TEST(FileFacts, FlagsSyntaxErrors) {
    EXPECT_TRUE(extract("python", "def broken(:\n").syntax_errors);
    EXPECT_FALSE(extract("python", "def fine():\n    pass\n").syntax_errors);
}

TEST(FileFacts, SkipsOversizedAndMinifiedInputUnparsed) {
    const std::string big((std::size_t{1} << 20) + 1, 'a');
    const auto large = extract("javascript", big);
    EXPECT_TRUE(large.unparsed);
    EXPECT_EQ(large.skip, extract::SkipReason::too_large);
    EXPECT_EQ(large.defs.size(), 0U);

    std::string minified;
    for (int i = 0; i < 400; ++i) {
        minified += "function f" + std::to_string(i) + "(a){return a+1};";
    }
    EXPECT_EQ(extract("javascript", minified).skip, extract::SkipReason::minified);
}

TEST(FileFacts, StopRequestedBeforeExtractionFailsCancelled) {
    std::stop_source stop;
    stop.request_stop();
    const ulsp::core::ArenaScope scope;
    auto result = extract::extract_file_facts(
        test::language("python"), "def f():\n    pass\n",
        {.registry = nullptr, .stop = stop.get_token(), .scratch = scope.resource(), .skip = {}});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code(), ulsp::core::ErrorCode::cancelled);
}

// A registry holding one copy of a built-in language with modified rules.
parse::LanguageRegistry with_rules(std::string_view id, const extract::ExtractionRules& rules) {
    auto spec = test::language(id).spec();
    spec.rules = rules;
    std::vector<parse::LanguageSpec> specs;
    specs.push_back(std::move(spec));
    return parse::LanguageRegistry(std::move(specs));
}

TEST(FileFacts, MatchLimitFlagsPartialInsteadOfHanging) {
    // Thousands of comments ahead of a definition keep thousands of
    // `(comment)* @doc .` matches in progress at once.
    std::string text;
    for (int i = 0; i < 3000; ++i) {
        text += "// line\n";
    }
    text += "function f() {}\n";
    auto rules = test::language("javascript").rules();
    rules.match_limit = 4;
    const auto registry = with_rules("javascript", rules);
    EXPECT_TRUE(extract("javascript", text, registry).partial);
    EXPECT_FALSE(extract("javascript", "// one\nfunction f() {}\n").partial);
}

TEST(FileFacts, PluginDeclaredLiteralsAreCollected) {
    auto rules = test::language("javascript").rules();
    rules.facts_query += R"scm(
(call_expression
  function: (member_expression property: (property_identifier) @_m (#eq? @_m "mount"))
  arguments: (arguments . (string) @literal.route))
)scm";
    const auto registry = with_rules("javascript", rules);
    const auto f =
        extract("javascript", "app.mount('/users/:id', handler);\nother('/not');\n", registry);
    ASSERT_EQ(f.literals.size(), 1U);
    EXPECT_EQ(f.str(f.literals.label[0]), "route");
    EXPECT_EQ(f.str(f.literals.value[0]), "/users/:id");
    EXPECT_EQ(f.literals.range[0].start_col, 10U);
}

TEST(FileFacts, ImportsCarrySpecAndBoundNames) {
    const auto f = extract("python", "from a.b import c, d as e\nimport os\n");
    ASSERT_EQ(f.imports.size(), 2U);
    EXPECT_EQ(f.str(f.imports.spec[0]), "a.b");
    ASSERT_EQ(f.imports.bound_count[0], 2U);
    EXPECT_EQ(f.str(f.imports.bound_names[f.imports.first_bound[0]]), "c");
    EXPECT_EQ(f.str(f.imports.bound_names[f.imports.first_bound[0] + 1]), "e");
    EXPECT_EQ(f.str(f.imports.spec[1]), "os");
}

TEST(FileFacts, TestMarkersLinkToTheirDefinition) {
    const auto f = extract("python", "def test_one():\n    pass\n\ndef helper():\n    pass\n");
    ASSERT_EQ(f.tests.size(), 1U);
    EXPECT_EQ(f.tests.def[0], find_def(f, "test_one"));
}

} // namespace
