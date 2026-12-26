// Which words a C or C++ declaration carries that are macros, and that the parser
// reads the declaration without them. What may be a type stays.
#include "analysis/grammars.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/prefix_macros.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using extract::kNone;
using test::extract;
using test::find_def;
using Words = std::vector<std::string>;

Words macros(std::string_view source) {
    Words out;
    for (const auto at : parse::prefix_macros(source, find_grammar("cpp")->language)) {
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

// A familiar macro name says nothing about its expansion in C or C++.
TEST(PrefixMacros, FoundationNamesDoNotRewriteCOrCpp) {
    for (const std::string_view language : {"c", "cpp"}) {
        for (const std::string_view name :
             {"NS_ENUM", "NS_OPTIONS", "NS_CLOSED_ENUM", "NS_ERROR_ENUM"}) {
            const std::string source = "#define " + std::string(name) + "(T,N) struct\ntypedef " +
                                       std::string(name) + "(int, Ignored) { int value; } Record;";
            const auto* grammar = find_grammar(language)->language;
            parse::ParserHandle raw{ts_parser_new()};
            ASSERT_TRUE(ts_parser_set_language(raw.get(), grammar));
            parse::TreeHandle want{ts_parser_parse_string(
                raw.get(), nullptr, source.data(), static_cast<std::uint32_t>(source.size()))};
            const auto got = parse::parse(
                {.language = grammar, .bytes = source, .old_tree = nullptr, .included_ranges = {}},
                {});
            ASSERT_TRUE(got);
            EXPECT_TRUE(parse::trees_equal(ts_tree_root_node(want.get()),
                                           ts_tree_root_node(got.value().get())))
                << language << ' ' << name;
        }
    }
}

TEST(PrefixMacros, ObjCDoesNotStripGenericPrefixes) {
    for (const std::string_view source :
         {"BOOL\n#if FLAG\nf(void);\n#else\ng(void);\n#endif\n",
          "BOOL\n#if FLAG\nf(void);\n#endif\n", "API void f(void);"}) {
        const auto* grammar = find_grammar("objc")->language;
        parse::ParserHandle raw{ts_parser_new()};
        ASSERT_TRUE(ts_parser_set_language(raw.get(), grammar));
        parse::TreeHandle want{ts_parser_parse_string(raw.get(), nullptr, source.data(),
                                                      static_cast<std::uint32_t>(source.size()))};
        const auto got = parse::parse(
            {.language = grammar, .bytes = source, .old_tree = nullptr, .included_ranges = {}}, {});
        ASSERT_TRUE(got);
        EXPECT_TRUE(
            parse::trees_equal(ts_tree_root_node(want.get()), ts_tree_root_node(got.value().get())))
            << source;
    }
}

TEST(PrefixMacros, ObjCEnumRewriteAndInteractiveEditsUseTheSameScan) {
    const auto* grammar = find_grammar("objc")->language;
    const std::string source = "BOOL\n#if FLAG\nf(void);\n#else\ng(void);\n#endif\n"
                               "typedef NS_ENUM(int, State) { StateOn };\n";
    const auto spans = parse::prefix_macros(source, grammar);
    ASSERT_EQ(spans.size(), 1U);
    EXPECT_EQ(spans.front().kind, parse::MacroSpan::Kind::enum_macro);
    EXPECT_EQ(source.substr(spans.front().begin, spans.front().end - spans.front().begin),
              "NS_ENUM(int, State)");
    auto doc = parse::InteractiveTree::open(grammar, source, {});
    ASSERT_TRUE(doc);
    const auto begin = static_cast<std::uint32_t>(source.find("NS_ENUM"));
    for (const std::string_view name : {"CUSTOM_", "NS_ENUM"}) {
        auto& tree = doc.value();
        ASSERT_TRUE(tree.apply({.begin = begin, .end = begin + 7, .replacement = name}, {}));
        const auto fresh = parse::parse(
            {.language = grammar, .bytes = tree.text(), .old_tree = nullptr, .included_ranges = {}},
            {});
        ASSERT_TRUE(fresh);
        EXPECT_TRUE(parse::trees_equal(ts_tree_root_node(tree.tree()),
                                       ts_tree_root_node(fresh.value().get())));
    }
    EXPECT_EQ(doc.value().divergences(), 0U);
}

TEST(PrefixMacros, OnlyCAndCppAndObjCHaveThem) {
    EXPECT_TRUE(parse::has_prefix_macros(cpp()));
    EXPECT_TRUE(parse::has_prefix_macros(find_grammar("c")->language));
    EXPECT_TRUE(parse::has_prefix_macros(find_grammar("objc")->language));
    EXPECT_FALSE(parse::has_prefix_macros(find_grammar("java")->language));
}

// Foundation's typedef macros name an enum. The name argument is kept at its own
// bytes so the grammar sees `typedef enum State { StateOn, StateOff };`, and what
// is extracted is an enum with members, not a type with two values.
TEST(PrefixMacros, FoundationEnumMacrosAreEnumsWithTheirMembers) {
    for (const std::string_view name :
         {"NS_ENUM", "NS_OPTIONS", "NS_CLOSED_ENUM", "NS_ERROR_ENUM"}) {
        SCOPED_TRACE(name);
        for (const std::string_view args :
             {"(NSInteger, State)", "(__typeof__(sizeof(struct { int x; })), State)",
              "(__typeof__(sizeof(struct { int x[2]; struct { int y; } z; })), State)",
              "(__typeof__((int[]){1, 2}), State)", " (NSInteger, State)", "(NSInteger,\nState)",
              "(\nNSInteger, State)", "/* open */ (NSInteger, /* name */ State /* close */ )",
              "(NSInteger, // name\n State\n)", "(\r\nNSInteger,\r\n State\r\n)"}) {
            SCOPED_TRACE(args);
            const std::string source = "typedef " + std::string(name) + std::string(args) +
                                       "{ StateOn,\n StateOff };\nvoid after(void) {}\n";
            const auto found = parse::prefix_macros(source, find_grammar("objc")->language);
            ASSERT_EQ(found.size(), 1U);
            EXPECT_EQ(found[0].kind, parse::MacroSpan::Kind::enum_macro);
            EXPECT_EQ(source.substr(found[0].begin, found[0].end - found[0].begin),
                      std::string(name) + std::string(args));
            EXPECT_EQ(source.substr(found[0].name_begin, found[0].name_end - found[0].name_begin),
                      "State");

            const auto f = extract("objc", source);
            const auto state = find_def(f, "State");
            ASSERT_NE(state, kNone) << source;
            EXPECT_EQ(f.defs.kind[state], extract::DefKind::enum_);
            const auto position = [&](std::uint32_t def, std::string_view word) {
                const auto begin = source.find(word);
                const auto end = begin + word.size();
                const auto line = static_cast<std::uint32_t>(
                    std::ranges::count(std::string_view(source).substr(0, begin), '\n'));
                const auto newline = source.rfind('\n', begin);
                const auto col = begin - (newline == std::string::npos ? 0 : newline + 1);
                const auto& range = f.defs.name_range[def];
                EXPECT_EQ(range.bytes.begin, begin);
                EXPECT_EQ(range.bytes.end, end);
                EXPECT_EQ(range.start_line, line);
                EXPECT_EQ(range.end_line, line);
                EXPECT_EQ(range.start_col, col);
                EXPECT_EQ(range.end_col, col + word.size());
            };
            position(state, "State");
            for (const std::string_view member : {"StateOn", "StateOff"}) {
                const auto def = find_def(f, "State." + std::string(member));
                ASSERT_NE(def, kNone) << source;
                EXPECT_EQ(f.defs.kind[def], extract::DefKind::enum_member) << member;
                position(def, member);
            }
            const auto after = find_def(f, "after");
            ASSERT_NE(after, kNone);
            position(after, "after");
        }
    }
}

TEST(PrefixMacros, MalformedEnumMacrosDoNotReadTheNextDeclaration) {
    for (const std::string_view broken :
         {"typedef NS_ENUM(int);", "typedef NS_ENUM(int;", "typedef NS_ENUM(int) ",
          "typedef NS_ENUM(int {", "typedef NS_ENUM(int }", "typedef NS_ENUM(int, 123)",
          "typedef NS_ENUM(int, Two Words)", "typedef NS_ENUM(int, State, Extra)",
          "typedef NS_ENUM(__typeof__(int;", "typedef NS_ENUM(__typeof__(struct { int x; };",
          "typedef NS_ENUM(__typeof__(int[2)), Broken) { Bad };",
          "typedef NS_ENUM(__typeof__(struct { int x; )), Broken) { Bad };"}) {
        SCOPED_TRACE(broken);
        const std::string source =
            std::string(broken) + "\ntypedef NS_OPTIONS(int, Valid) { Value };\n";
        const auto spans = parse::prefix_macros(source, find_grammar("objc")->language);
        ASSERT_EQ(
            std::ranges::count(spans, parse::MacroSpan::Kind::enum_macro, &parse::MacroSpan::kind),
            1);
        const auto span =
            std::ranges::find(spans, parse::MacroSpan::Kind::enum_macro, &parse::MacroSpan::kind);
        EXPECT_EQ(source.substr(span->name_begin, span->name_end - span->name_begin), "Valid");
    }
    std::string repeated;
    for (int i = 0; i < 20000; ++i) {
        repeated += "typedef NS_ENUM(int);\n";
    }
    EXPECT_TRUE(parse::prefix_macros(repeated, find_grammar("objc")->language).empty());
}

// A non-typedef use is a call, not an enum; and the plain spelling still indexes.
TEST(PrefixMacros, PlainTypedefEnumsAreUnchanged) {
    for (const std::string_view source : {"NS_ENUM(NSInteger, State) f(void);"}) {
        SCOPED_TRACE(source);
        EXPECT_EQ(parse::prefix_macros(source, find_grammar("objc")->language).size(), 0U);
    }
    for (const std::string_view source : {"typedef enum { A, B } State;"}) {
        const auto f = extract("objc", source);
        const auto state = find_def(f, "State");
        ASSERT_NE(state, kNone);
        EXPECT_EQ(f.defs.kind[state], extract::DefKind::enum_);
        for (const std::string_view member : {"A", "B"}) {
            const auto def = find_def(f, "State." + std::string(member));
            ASSERT_NE(def, kNone);
            EXPECT_EQ(f.defs.kind[def], extract::DefKind::enum_member) << member;
        }
    }
}

} // namespace
