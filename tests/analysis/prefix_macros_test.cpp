// Which words a C or C++ declaration carries that are macros, and that the parser
// reads the declaration without them. What may be a type stays.
#include "analysis/grammars.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/prefix_macros.hpp"

#include <gtest/gtest.h>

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
    EXPECT_TRUE(parse::has_prefix_macros(cpp()));
    EXPECT_TRUE(parse::has_prefix_macros(find_grammar("c")->language));
    EXPECT_FALSE(parse::has_prefix_macros(find_grammar("java")->language));
}

} // namespace
