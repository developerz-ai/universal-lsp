#include "analysis/extract/file_facts.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;
using extract::kNone;
using test::extract;
using test::find_def;

TEST(FileFacts, CppMemberAliasesRetainTheirTargets) {
    const auto f = extract("cpp", "template<class T> struct Box { using type = T; "
                                  "typedef T other, *pointer, array[4], (*callback)(int), &ref; "
                                  "using alias = const T*; };\n");
    const auto owner = find_def(f, "Box");
    ASSERT_NE(owner, kNone);
    ASSERT_EQ(f.cpp->member_alias_name.size(), 7U);
    const std::string_view names[] = {"type",     "other", "pointer", "array",
                                      "callback", "ref",   "alias"};
    const std::string_view targets[] = {"T", "T", "T*", "T[4]", "T(*)(int)", "T&", "const T*"};
    for (std::size_t i = 0; i < 7; ++i) {
        EXPECT_EQ(f.cpp->member_alias_owner[i], owner);
        EXPECT_EQ(f.str(f.cpp->member_alias_name[i]), names[i]);
        EXPECT_EQ(f.str(f.cpp->member_alias_target[i]), targets[i]);
    }
    const auto qualified = extract("cpp", "struct Box { typedef const int number; };\n");
    ASSERT_EQ(qualified.cpp->member_alias_name.size(), 1U);
    EXPECT_EQ(qualified.str(qualified.cpp->member_alias_target[0]), "const int");
    const auto trailing = extract("cpp", "struct Box { typedef int const number; };\n");
    ASSERT_EQ(trailing.cpp->member_alias_name.size(), 1U);
    EXPECT_EQ(trailing.str(trailing.cpp->member_alias_target[0]), "int const");
}

TEST(FileFacts, CppNamedCastsAreNotFunctionCalls) {
    const auto f = extract("cpp", "int f(int x) { return static_cast<int>(x); }\n"
                                  "int g(int x) { return convert<int>(x); }\n");
    bool call = false;
    for (std::size_t i = 0; i < f.refs.size(); ++i) {
        const auto name = f.str(f.refs.name[i]);
        EXPECT_NE(name, "static_cast");
        call |= name == "convert" && f.refs.context[i] == extract::RefContext::call;
    }
    EXPECT_TRUE(call);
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
extern "C" {
#if A
static void linked() {}
#endif
}
namespace n {
static int declared();
}
)cpp");
    for (const auto name : {"top", "n::nested", "linked", "n::declared"}) {
        const auto def = find_def(f, name);
        ASSERT_NE(def, kNone) << name;
        EXPECT_EQ(f.defs.visibility[def], extract::Visibility::file) << name;
    }
    const auto member = find_def(f, "n::C::member");
    ASSERT_NE(member, kNone);
    EXPECT_NE(f.defs.visibility[member], extract::Visibility::file);
}

TEST(FileFacts, ASwiftExtensionsConformanceBelongsToTheExtendedType) {
    const auto f = extract("swift", "struct Outer { struct Inner {} }\n"
                                    "extension Outer: Named {}\n"
                                    "extension Outer.Inner: Sized {}\n"
                                    "extension Elsewhere: Shared {}\n");
    const auto owner = [&](std::string_view base) -> std::string {
        for (std::size_t i = 0; i < f.refs.size(); ++i) {
            if (f.refs.context[i] == extract::RefContext::inherit &&
                f.str(f.refs.name[i]) == base) {
                const auto def = f.refs.enclosing[i];
                return def == kNone ? "none" : std::string(f.str(f.defs.qualified_name[def]));
            }
        }
        return "no such base";
    };
    EXPECT_EQ(owner("Named"), "Outer");
    EXPECT_EQ(owner("Sized"), "Outer.Inner");
    // Declared in another file: an edge leaves a definition of its own file.
    EXPECT_EQ(owner("Shared"), "none");
}

TEST(FileFacts, NamesOfOneDeclarationAreSiblings) {
    const auto java = extract("java", "class A {\n  int a, b;\n}\n");
    EXPECT_NE(find_def(java, "A.a"), kNone);
    EXPECT_NE(find_def(java, "A.b"), kNone);
    const auto swift = extract("swift", "enum Color { case red, green }\n");
    EXPECT_NE(find_def(swift, "Color.red"), kNone);
    EXPECT_NE(find_def(swift, "Color.green"), kNone);
    const auto cpp = extract("cpp", "namespace a::b { void f(); }\n");
    EXPECT_NE(find_def(cpp, "a::b"), kNone);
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
    // Where the alias is visible: resolve_cpp_lookup_test.cpp,
    // CppAliasIsVisibleAfterItsDeclarationInItsScope.
    EXPECT_EQ(f.namespace_aliases.scope_kind[0], extract::CppScope::space);
}

// #212: what a using-declaration binds is decided by where it stands.
TEST(FileFacts, CppUsingDeclarationKeepsItsScopeAndPosition) {
    constexpr std::string_view source = "#ifndef GUARD_H\n#define GUARD_H\n"
                                        "namespace a { void f(); }\n"
                                        "#if A\nusing a::f;\n#endif\n"
                                        "struct S : B { using B::g; };\n"
                                        "void run() { { using  enum E; } }\n"
                                        "enum Plain { one }; enum class Scoped { two };\n"
                                        "#endif\n";
    const auto f = extract("cpp", source);
    const auto& usings = f.cpp->usings;
    ASSERT_EQ(usings.size(), 4U);
    const auto text = [&](extract::Span at) { return source.substr(at.begin, at.end - at.begin); };
    const std::vector<std::string_view> paths{"a::f", "B::g", "E", "Plain"};
    const std::vector<extract::CppScope> kinds{extract::CppScope::file, extract::CppScope::type,
                                               extract::CppScope::block, extract::CppScope::file};
    for (std::size_t i = 0; i < usings.size(); ++i) {
        SCOPED_TRACE(paths[i]);
        EXPECT_EQ(f.str(usings.path[i]), paths[i]);
        EXPECT_EQ(usings.scope_kind[i], kinds[i]);
        EXPECT_EQ(usings.enumerators[i], i >= 2 ? 1 : 0);
    }
    EXPECT_EQ(text(usings.statement[0]), "using a::f;");
    EXPECT_EQ(text(usings.scope[2]), "{ using  enum E; }");
    EXPECT_TRUE(f.cpp->include_once);
    EXPECT_TRUE(f.cpp->macro.empty()) << "the guard is no macro a name can mean";
    ASSERT_EQ(f.cpp->conditionals.size(), 1U);
    EXPECT_TRUE(text(f.cpp->conditionals[0]).starts_with("#if A"));
}

TEST(FileFacts, CppUsingDeclarationsKeepQualifierPositionAndScope) {
    constexpr std::string_view source = "namespace lib { int f(); }\n"
                                        "namespace outer {\n"
                                        "using /* re-export */ a::f;\n"
                                        "void g() { using b::h /* last */; }\n"
                                        "}\n"
                                        "int f();\n";
    const auto f = extract("cpp", source);
    const auto& usings = f.cpp->usings;
    ASSERT_EQ(usings.size(), 2U);
    const auto text = [&](extract::Span at) { return source.substr(at.begin, at.end - at.begin); };
    EXPECT_EQ(f.str(usings.path[0]), "a::f");
    EXPECT_EQ(text(usings.statement[0]), "using /* re-export */ a::f;");
    EXPECT_EQ(f.str(usings.path[1]), "b::h");
    EXPECT_EQ(text(usings.statement[1]), "using b::h /* last */;");
    EXPECT_EQ(usings.enumerators, (std::vector<std::uint8_t>{0, 0}));
    // Each has the scope around it.
    EXPECT_LT(usings.scope[0].begin, usings.scope[1].begin);
    EXPECT_EQ(text(usings.scope[0]),
              "{\nusing /* re-export */ a::f;\nvoid g() { using b::h /* last */; }\n}");
    EXPECT_EQ(text(usings.scope[1]), "{ using b::h /* last */; }");
}

TEST(FileFacts, CppOtherUsingFormsAreNotUsingDeclarations) {
    const auto f = extract("cpp", "namespace lib { int v; enum class E { k }; struct T {}; }\n"
                                  "namespace outer {\n"
                                  "using namespace lib;\n"
                                  "using /* comment */ namespace lib::nested;\n"
                                  "using enum lib::E;\n"
                                  "using   enum lib::E;\n"
                                  "using /* comment */ enum lib::E;\n"
                                  "using Alias = lib::T;\n"
                                  "}\n");
    ASSERT_EQ(f.namespace_directives.size(), 2U);
    EXPECT_EQ(f.str(f.namespace_directives.name[0]), "lib");
    EXPECT_EQ(f.str(f.namespace_directives.name[1]), "lib::nested");
    // `using enum` brings in the enumerators, never the name; an alias is a
    // hidden name, no using at all.
    ASSERT_EQ(f.cpp->usings.size(), 3U);
    EXPECT_EQ(f.cpp->usings.enumerators, (std::vector<std::uint8_t>{1, 1, 1}));
    for (const auto path : f.cpp->usings.path) {
        EXPECT_EQ(f.str(path), "lib::E");
    }
    // None is an import either.
    EXPECT_EQ(f.imports.size(), 0U);
}

// A brace each branch opens, an `else if` of one: the directives still pair up.
TEST(FileFacts, CppBranchesPairWhereTheTreeDoesNot) {
    constexpr std::string_view source =
        "#ifndef H_\n#define H_\n#if A\nvoid f(int a) {\n#else\nvoid f() {\n#endif\n"
        "  if (a) {\n    g();\n#if B\n  } else if (b) {\n    h();\n#endif\n  }\n}\n"
        "#ifdef C\nint c;\n#endif\n#endif  // H_\n";
    const auto f = extract("cpp", source);
    std::vector<std::string_view> branches;
    for (const auto at : f.cpp->conditionals) {
        branches.push_back(source.substr(at.begin, at.end - at.begin));
    }
    EXPECT_EQ(branches, (std::vector<std::string_view>{
                            "#if A\nvoid f(int a) {\n", "#else\nvoid f() {\n",
                            "#if B\n  } else if (b) {\n    h();\n", "#ifdef C\nint c;\n"}));
    EXPECT_TRUE(f.cpp->include_once);
}

TEST(FileFacts, APragmaOnceUnderAnIfIsNone) {
    EXPECT_TRUE(extract("cpp", "#pragma once\nint a;\n").cpp->include_once);
    EXPECT_FALSE(extract("cpp", "#if 0\n#pragma once\n#endif\nint a;\n").cpp->include_once);
    EXPECT_TRUE(extract("cpp", "#ifndef A_\n#define A_\n#if B\n#pragma once\n#endif\n#endif\n")
                    .cpp->include_once);
}

TEST(FileFacts, CppConditionalsAreBranches) {
    constexpr std::string_view source = "#if A\nint a;\n#elif B\n#ifdef C\nint c;\n#endif\n"
                                        "#else\nint b;\n#endif\n#if D\n#endif\n";
    const auto f = extract("cpp", source);
    std::vector<std::string_view> branches;
    for (const auto at : f.cpp->conditionals) {
        branches.push_back(source.substr(at.begin, at.end - at.begin));
    }
    EXPECT_EQ(branches, (std::vector<std::string_view>{
                            "#if A\nint a;\n", "#elif B\n#ifdef C\nint c;\n#endif\n",
                            "#ifdef C\nint c;\n", "#else\nint b;\n", "#if D\n"}));
}

TEST(FileFacts, CppLocalVariablesAreNoReadReferences) {
    const auto f = extract("cpp", "int run(int p) { int x = p; return x; }\n"
                                  "int other() { return limit; }\n");
    std::vector<std::string_view> reads;
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        if (f.refs.context[r] == extract::RefContext::read) {
            reads.push_back(f.str(f.refs.name[r]));
        }
    }
    EXPECT_EQ(reads, std::vector<std::string_view>{"limit"});
}

TEST(FileFacts, CppTemplateCallAndArrayBoundAreReferences) {
    // Globals: a local n/x is deliberately absent from references (locals are
    // resolved separately), but a bound and a call argument still use them.
    constexpr std::string_view source = "int n, x;\nvoid f() { int a[n]; f<0>(x); }\n";
    const auto f = extract("cpp", source);
    const auto names = [&](extract::RefContext context) {
        std::vector<std::string_view> out;
        for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
            if (f.refs.context[r] == context) {
                out.push_back(f.str(f.refs.name[r]));
            }
        }
        return out;
    };
    EXPECT_EQ(names(extract::RefContext::call), std::vector<std::string_view>{"f"});
    EXPECT_EQ(names(extract::RefContext::read), (std::vector<std::string_view>{"n", "x"}));

    const auto adl = extract("cpp", "namespace ns { struct X {}; }\n"
                                    "void run(ns::X x) { f<0>(x); }\n");
    ASSERT_EQ(adl.cpp->argument_call.size(), 1U);
    ASSERT_EQ(adl.cpp->argument_type.size(), 1U);
    const auto call = adl.cpp->argument_call[0];
    ASSERT_LT(call, adl.refs.size());
    EXPECT_EQ(adl.refs.context[call], extract::RefContext::call);
    EXPECT_EQ(adl.str(adl.refs.name[call]), "f");
    EXPECT_EQ(adl.str(adl.cpp->argument_type[0]), "ns::X");
}

TEST(FileFacts, CppCallArgumentsReadGlobalsButNotLocals) {
    const auto f = extract("cpp", "int global; void run(int local) { f(global, local); "
                                  "f<0>(global, local); }\n");
    std::vector<std::string_view> reads;
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        if (f.refs.context[r] == extract::RefContext::read) {
            reads.push_back(f.str(f.refs.name[r]));
        }
    }
    EXPECT_EQ(reads, (std::vector<std::string_view>{"global", "global"}));
}

TEST(FileFacts, CppUnbracedArmDeclarationDoesNotWriteOuterVariable) {
    const auto f = extract("cpp", "int x;\nvoid g(bool b) { if (b) int x = 0; }\n"
                                  "void assign() { x = 1; }\n");
    std::vector<std::string_view> writers;
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        if (f.refs.context[r] == extract::RefContext::write && f.str(f.refs.name[r]) == "x") {
            const auto def = f.refs.enclosing[r];
            ASSERT_NE(def, kNone);
            writers.push_back(f.str(f.defs.qualified_name[def]));
        }
    }
    EXPECT_EQ(writers, std::vector<std::string_view>{"assign"});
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

// Without the macro's definition the grammar reads `API store_status` as a
// variable with no `;`, and what follows as a call.
TEST(FileFacts, APrototypeBehindAnExportMacroIsNoCall) {
    const std::string header = "typedef struct store store;\n\n"
                               "/* *out is set on success only. */\n"
                               "API\nstore_status store_create(store** out);\n\n"
                               "/* NULL is fine. */\nAPI\nvoid store_destroy(store* s);\n";
    for (const auto* language : {"c", "cpp"}) {
        const auto f = extract(language, header);
        EXPECT_NE(find_def(f, "store_create"), kNone) << language;
        EXPECT_NE(find_def(f, "store_destroy"), kNone) << language;
        EXPECT_EQ(std::ranges::count(f.refs.context, extract::RefContext::call), 0) << language;
    }
    // A statement being typed in a body is still followed by a call.
    const auto typing = extract("c", "int run(int);\nvoid f(void) {\n  int x\n  run(1);\n}\n");
    EXPECT_EQ(std::ranges::count(typing.refs.context, extract::RefContext::call), 1);
}

TEST(FileFacts, ATestMarkedTwiceIsOneTest) {
    const auto f = extract("csharp", "class T {\n"
                                     "  [TestCase(1)]\n  [TestCase(2)]\n  [TestCase(3)]\n"
                                     "  public void Adds(int n) {}\n"
                                     "  [Test] public void Subtracts() {}\n}\n");
    ASSERT_EQ(f.tests.kind.size(), 2U);
    EXPECT_EQ(f.tests.def[0], find_def(f, "T.Adds"));
    EXPECT_EQ(f.tests.def[1], find_def(f, "T.Subtracts"));
}

TEST(FileFacts, TestMarkersLinkToTheirDefinition) {
    const auto f = extract("python", "def test_one():\n    pass\n\ndef helper():\n    pass\n");
    ASSERT_EQ(f.tests.size(), 1U);
    EXPECT_EQ(f.tests.def[0], find_def(f, "test_one"));
}

} // namespace
