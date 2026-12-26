// Which words a C or C++ declaration carries that are macros, and that the parser
// reads the declaration without them. What may be a type stays.
#include "analysis/grammars.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/prefix_macros.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Words = std::vector<std::string>;

Words macros(std::string_view source) {
    Words out;
    for (const auto at : parse::prefix_macros(source)) {
        out.emplace_back(source.substr(at.begin, at.end - at.begin));
    }
    return out;
}

const TSLanguage* cpp() {
    return find_grammar("cpp")->language;
}

bool parses(std::string_view source) {
    const auto tree = parse::parse(
        {.language = cpp(), .bytes = source, .old_tree = nullptr, .included_ranges = {}}, {});
    return !ts_node_has_error(ts_tree_root_node(tree.value().get()));
}

TEST(PrefixMacros, AWordADeclarationDoesWithoutIsOne) {
    for (const std::string_view source : {"API void f();",
                                          "API int f(int n) { return n; }",
                                          "static API void f();",
                                          "API static void f();",
                                          "extern \"C\" API void f();",
                                          "API const char* f();",
                                          "API const Foo& f();",
                                          "API Foo f(int);",
                                          "API Foo* f();",
                                          "API ns::Foo f();",
                                          "API Foo (f)(int);",
                                          "API const Foo (f) (int);",
                                          "API std::vector<int> f();",
                                          "API struct s* f(void);",
                                          "API int count;",
                                          "void f() { API { g(); } }",
                                          "class X { ~X() { API { g(); } CATCH(...) {} } };",
                                          "template <class T> API auto f(T t) -> T;",
                                          "class API X {};",
                                          "struct API X : Y {};",
                                          "class API X final {};",
                                          "enum API X { A };",
                                          "enum API X : int { A };",
                                          "enum class API X : unsigned char { A };",
                                          "enum API X : std::uint8_t { A };",
                                          "int n = 1'000; API void f();",
                                          "class X { API X(int n) : n_(n) {} int n_; };",
                                          "class X { API ~X(); };",
                                          "class X { public: API void f(); };",
                                          "class X { API public: X(int n); };",
                                          "class X { friend API void f(); };",
                                          "API X::X(int n) {}",
                                          "API X::~X() {}",
                                          "namespace a { API void f(); }",
                                          "extern \"C\" { API void f(); }",
                                          "#include \"x.h\"\nAPI\nvoid f();"}) {
        EXPECT_EQ(macros(source), Words{"API"}) << source;
        EXPECT_TRUE(parses(source)) << source;
    }
    EXPECT_EQ(macros("API NODISCARD int f();"), (Words{"API", "NODISCARD"}));
    EXPECT_EQ(macros("NO_WARNING(4251)\nclass API X { int n; };"), Words{"API"});
    EXPECT_EQ(macros("class X { API\npublic slots: void f(); };"), Words{"API"});
    EXPECT_EQ(macros("class X { API INLINE X(int); };"), (Words{"API", "INLINE"}));
    EXPECT_EQ(macros("BEGIN_NS\nnamespace a { void f(); }\nEND_NS\n"),
              (Words{"BEGIN_NS", "END_NS"}));
    EXPECT_EQ(macros("LONG WINAPI f(int);"), Words{"WINAPI"}) << "the first is its type";
}

// Godot's `_WARN_UNUSED_` and `_FORCE_INLINE_`.
TEST(PrefixMacros, AMacroMayStartWithUnderscores) {
    for (const std::string word : {"_API", "_FORCE_INLINE_", "__API_2"}) {
        for (const std::string after :
             {" void f();", " Foo* f();", " ns::Foo f(int n) { return g(n); }"}) {
            EXPECT_EQ(macros(word + after), Words{word}) << word << after;
        }
        for (const std::string& source :
             {"class " + word + " X { int n; };", "class " + word + " X : private Y {};",
              "template <class T> class " + word + " X { class Y { int n; }; };",
              "class X { " + word + " ns::Foo f(int n) { return g(n); } int a; " + "};"}) {
            EXPECT_EQ(macros(source), Words{word}) << source;
            EXPECT_TRUE(parses(source)) << source;
        }
    }
    EXPECT_EQ(macros("_INLINE_ AABB f(int n);"), Words{"_INLINE_"}) << "the second is its type";
    EXPECT_EQ(macros("class X { _INLINE_ RID f() const { return n; } };"), Words{"_INLINE_"});
    for (const std::string_view source :
         {"_Bool f(int);", "__int64 x = 1;", "struct _FOO { int n; };", "_1A void f();",
          "___ void f();", "struct _FOO *f(void);", "typedef struct _FOO FOO;"}) {
        EXPECT_EQ(macros(source), Words{}) << source;
    }
}

// `Q_PROPERTY(...)` in a class has no `;`: read with what follows, it takes that apart.
TEST(PrefixMacros, ACallInAClassWithoutASemicolonIsOne) {
    for (const std::string_view after :
         {"};", " public: int n; };", " int n; };", " Foo f; };", " ns::Foo f(); };",
          " Foo* f(); };", " std::vector<int> f(); };", " ~X(); };", " X(int n); };",
          " API void f(); };", "\n#if A\n int n;\n#endif\n};"}) {
        for (const std::string call : {"CALL(int size READ size)", "CALL(\"a\", \"b\")", "CALL(A)",
                                       "CALL((a), b)", "CALL()"}) {
            const auto source = "class X { " + call + std::string(after);
            const auto found = macros(source);
            ASSERT_FALSE(found.empty()) << source;
            EXPECT_EQ(found.front(), call) << source;
            EXPECT_TRUE(parses(source)) << source;
        }
    }
    EXPECT_EQ(macros("class X { Q_OBJECT CALL(int a B c)\n CALL(A) CALL(1) public: int n; };"),
              (Words{"Q_OBJECT", "CALL(int a B c)", "CALL(A)", "CALL(1)"}));
    EXPECT_TRUE(parses("class X {\n  CALL(int a\n       READ b)\n  int n;\n};"));
}

// What stands above decides whether `LIB_BEGIN` is seen, and so what is in `lib`.
TEST(PrefixMacros, AWordOnALineOfItsOwnIsOneWhateverIsAboveAndBelow) {
    for (const std::string above :
         {"", "PRAGMA(push)\n", "PRAGMA(push)\n\nPRAGMA(\"Og\")\n", "int n;\n",
          "TEST(a, b) { f(); }\n", "#if A\nPRAGMA(x)\n#endif\n"}) {
        for (const std::string below :
             {"int f();", "TEST(a, b) { f(); }", "BENCH(f);", "BOOL f(int);", "BOOL WINAPI f(int);",
              "template <class T> void f();", "namespace a {}", "PRAGMA(pop)"}) {
            const auto source = above + "LIB_END\n\n" + below + "\n";
            const auto found = macros(source);
            EXPECT_EQ(std::ranges::count(found, "LIB_END"), 1) << source;
        }
    }
    EXPECT_EQ(macros("PRAGMA(push)\nAPI int f();"), Words{"API"});
    EXPECT_EQ(macros("LIB_BEGIN\nLIB_EXPORT\nint f();"), (Words{"LIB_BEGIN", "LIB_EXPORT"}));
    for (const std::string_view source :
         {"BOOL\nIS_OPEN(int n) { return n; }", "MY_TYPE IS_OPEN(int n);", "MY_TYPE\nopen(int n);",
          "PRAGMA(push)\nBOOL f(int);", "class X { MY_TYPE\nIS_OPEN(int n); };",
          "void f() { MY_CALL\nTWO(1); }", "TYPE(int)\nf(int n);", "TEST(a, b)\n{ f(); }"}) {
        EXPECT_EQ(macros(source), Words{}) << source;
    }
    EXPECT_EQ(macros("LONG\nWINAPI f(int);"), Words{"WINAPI"}) << "the first is its type";
}

TEST(PrefixMacros, ACallThatMayDeclareStays) {
    for (const std::string_view source :
         {"class X { CALL(int n); };", "class X { CALL(int n) const; };",
          "class X { CALL(int n) noexcept; };", "class X { CALL(int n) override { } };",
          "class X { CALL(int n) { } };", "class CALL { CALL(int n) : n_(n) {} int n_; };",
          "class CALL { CALL(int n) noexcept; };", "class X { TYPE(int) f(int n); };",
          "class X { CALL(a) CALL(b); };", "class X { CALL(a };", "class X { CALL(a; int n; };",
          "namespace a { CALL(int) void f(); }", "void f() { CALL(1) return; }",
          "struct X { int CALL(int n); };"}) {
        EXPECT_EQ(macros(source), Words{}) << source;
    }
}

// doctest and Catch2 name a test by a text, where a function has parameters.
TEST(PrefixMacros, ATextAmongParametersIsNotShown) {
    EXPECT_EQ(macros("TEST_CASE(\"a b\") { run(); }"), Words{"\"a b\""});
    EXPECT_EQ(macros("TEST_CASE(\"a\", \"[b]\") {}"), (Words{"\"a\",", " \"[b]\""}));
    EXPECT_EQ(macros("TEST_CASE_FIXTURE(ns::Fix, \"a\") {}"), Words{", \"a\""});
    EXPECT_EQ(macros("TEST_CASE_METHOD(Fix<int, 3>, \"a\", \"[b]\") {}"),
              (Words{", \"a\"", ", \"[b]\""}));
    EXPECT_EQ(macros("TEMPLATE_TEST_CASE(\"a\", \"[b]\", int, ns::T<2>) {}"),
              (Words{"\"a\",", " \"[b]\","}));
    EXPECT_EQ(macros("TEST_CASE(\"a\" * doctest::skip(true)) {}"),
              Words{"\"a\" * doctest::skip(true)"});
    for (
        const std::string_view source :
        {"TEST_CASE(\"a b\") { run(); }", "TEST_CASE(\"a\", \"[b]\") {}",
         "TEST_CASE_FIXTURE(ns::Fix, \"a\") {}", "TEST_CASE_METHOD(Fix<int, 3>, \"a\", \"[b]\") {}",
         "TEMPLATE_TEST_CASE(\"a\", \"[b]\", int, ns::T<2>) {}",
         "TEST_CASE(\"a\" * doctest::skip(true)) {}",
         "SCENARIO(\"a\") { GIVEN(\"b\") { WHEN(\"c\") { run(); } } }",
         "TEST_CASE(\"a\") {\n  int n = 1;\n  SECTION(\"b\") { run(n); }\n  CHECK(n == 1);\n}\n"}) {
        EXPECT_TRUE(parses(source)) << source;
    }
}

TEST(PrefixMacros, ATextThatIsAnArgumentStays) {
    for (const std::string_view source :
         {"void f() { LOG(\"a\"); }", "void f() { CHECK(a, \"b\"); }", "void f() { LOG(\"a\") }",
          "void f() { if (IS(\"a\")) {} }", "int n = LEN(\"a\");", "TEST(A, B) {}",
          "void f(const char* s = \"a\") {}", "void f() { log(\"a\"); { } }"}) {
        EXPECT_EQ(macros(source), Words{}) << source;
    }
}

TEST(PrefixMacros, WhatMayBeATypeANameOrAValueStays) {
    for (const std::string_view source : {"DWORD f(int);",
                                          "FILE* f();",
                                          "DWORD x = 1;",
                                          "DWORD const x = 1;",
                                          "BOOL X::ready();",
                                          "struct FOO x;",
                                          "struct FOO { int n; };",
                                          "struct FOO* f(void);",
                                          "class AST final {};",
                                          "struct AST final : Base {};",
                                          "struct s { enum COLOR c : 2; int d; };",
                                          "struct s { enum COLOR c : WIDTH; int d; };",
                                          "enum E { AAA };",
                                          "void f() { return AAA{1}; }",
                                          "int a[] = {AAA{1}};",
                                          "enum E { AAA, BBB = 1 };",
                                          "int a[] = {AAA};",
                                          "void f() { return AAA; }",
                                          "void f() { AAA; }",
                                          "void f() { AAA(1); }",
                                          "void f(DWORD n);",
                                          "void f() { if (x) RETURN; }",
                                          "#define API int f();\n",
                                          "// API void f();\n",
                                          "const char* s = \"API void f();\";",
                                          "const char* s = R\"(\nAPI void f();\n)\";",
                                          "TEST(A, B) {}",
                                          "AB void f();",
                                          "Api void f();",
                                          "int API;"}) {
        EXPECT_EQ(macros(source), Words{}) << source;
    }
}

// An edit in one place can make a word a macro in another: the tree is the one of the
// text, whatever led to it.
TEST(PrefixMacros, AnEditElsewhereParsesAsAFreshText) {
    const std::string source = "class Y { API X(int n) : n_(n), m_{n} {} int n_, m_; };\n";
    auto doc = parse::InteractiveTree::open(cpp(), source, {});
    ASSERT_TRUE(doc);
    auto& tree = doc.value();
    const auto fresh = [](std::string_view text) {
        return parse::parse(
            {.language = cpp(), .bytes = text, .old_tree = nullptr, .included_ranges = {}}, {});
    };
    for (const std::string_view name : {"X", "Y", "X"}) { // the class `X(int)` constructs, or not
        ASSERT_TRUE(tree.apply({.begin = 6, .end = 7, .replacement = name}, {}));
        const auto want = fresh(tree.text());
        EXPECT_TRUE(parse::trees_equal(ts_tree_root_node(tree.tree()),
                                       ts_tree_root_node(want.value().get())))
            << tree.text();
    }
    EXPECT_EQ(tree.divergences(), 0U);
}

TEST(PrefixMacros, OnlyCAndCppHaveThem) {
    const auto unseen = [](const char* language) {
        return parse::unseen_macros(find_grammar(language)->language, "API void f();").size();
    };
    EXPECT_EQ(unseen("cpp"), 1U);
    EXPECT_EQ(unseen("c"), 1U);
    EXPECT_EQ(unseen("objc"), 0U);
    EXPECT_EQ(unseen("java"), 0U);
}

} // namespace
