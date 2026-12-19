// A `.h` is C until its text holds a construct only C++ has (plugins/cpp:
// `content_markers`). Wrong is worse than unsure: what C allows never decides.
#include "analysis/parse/language_registry.hpp"
#include "engine/core/error.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using parse::LanguageRegistry;
using ulsp::plugin::ContentMarkers;

TEST(ExtractionRegression, TemplateFactsStayWithTheirDefinitions) {
    const auto f = test::extract("cpp", "template<class T> struct Outer {\n"
                                        "  template<int N> struct Inner {};\n"
                                        "};\n"
                                        "template<class U, int N> struct Later {};\n");
    ASSERT_EQ(f.cpp->template_definition.size(), 3U);
    ASSERT_EQ(f.cpp->template_kinds.size(), 3U);
    for (std::size_t i = 0; i < f.cpp->template_definition.size(); ++i) {
        const auto def = f.cpp->template_definition[i];
        ASSERT_LT(def, f.defs.size());
        const auto name = f.str(f.defs.name[def]);
        if (name == "Outer") {
            EXPECT_EQ(f.str(f.cpp->template_kinds[i]), "t");
        } else if (name == "Inner") {
            EXPECT_EQ(f.str(f.cpp->template_kinds[i]), "v");
        } else {
            EXPECT_EQ(name, "Later");
            EXPECT_EQ(f.str(f.cpp->template_kinds[i]), "tv");
        }
    }
}

TEST(ExtractionRegression, PrimitiveBindingsInsideNestedDefinitions) {
    const auto f = test::extract("cpp", "struct Outer {\n"
                                        "  int field;\n"
                                        "  void method(int argument) { int local = argument; }\n"
                                        "};\n");
    bool found = false;
    for (std::size_t i = 0; i < f.bindings.size(); ++i) {
        if (f.str(f.bindings.name[i]) != "local")
            continue;
        found = true;
        EXPECT_EQ(f.str(f.bindings.type[i]), "int");
        ASSERT_LT(f.bindings.scope[i], f.defs.size());
        EXPECT_EQ(f.str(f.defs.name[f.bindings.scope[i]]), "method");
    }
    EXPECT_TRUE(found);
}

TEST(ExtractionRegression, RepeatedAliasesKeepTheirOwnersAndTargets) {
    std::string source;
    constexpr int count = 100;
    for (int i = 0; i < count; ++i) {
        const auto n = std::to_string(i);
        source += "using Global" + n + " = int;\n";
        source += "struct Box" + n + " { using Type = int; typedef int *Pointer; };\n";
    }
    const auto f = test::extract("cpp", source);
    ASSERT_EQ(f.cpp->member_alias_owner.size(), 3U * count);
    for (int i = 0; i < count; ++i) {
        const auto n = std::to_string(i);
        for (int j = 0; j < 3; ++j) {
            const auto index = static_cast<std::size_t>(3 * i + j);
            const auto owner = f.cpp->member_alias_owner[index];
            ASSERT_LT(owner, f.defs.size());
            EXPECT_EQ(f.str(f.defs.name[owner]), j == 0 ? "Global" + n : "Box" + n);
            EXPECT_EQ(f.str(f.cpp->member_alias_name[index]),
                      j == 0 ? "Global" + n : (j == 1 ? "Type" : "Pointer"));
            EXPECT_EQ(f.str(f.cpp->member_alias_target[index]), j == 2 ? "int*" : "int");
        }
    }
}

std::string_view header(std::string_view text, const parse::DetectOverrides& overrides = {}) {
    const auto* lang = LanguageRegistry::builtin().detect("include/x.h", text, overrides);
    return lang == nullptr ? "<none>" : lang->id();
}

TEST(HeaderLanguage, ConstructsOnlyCppHasMakeItCpp) {
    for (const std::string_view text : {"namespace a {\n}\n",
                                        "namespace a::b { int f(); }\n",
                                        "inline namespace v1 {\n}\n",
                                        "using namespace a;\n",
                                        "class X {\n};\n",
                                        "class API X {\n};\n",
                                        "class X final {};\n",
                                        "class X : public Y {};\n",
                                        "class X : public ::a::Y {};\n",
                                        "struct Base { int x; };\nstruct Derived : Base {};\n",
                                        "class X : a::Y {};\n",
                                        "struct X : virtual Y {\n};\n",
                                        "struct X : public Y {};\n",
                                        "std::string f();\n",
                                        "struct D : Base<T> {\n",
                                        "class D : Base<T> {};\n",
                                        "struct D : ns::Base<int> {};\n",
                                        "class D : public Base<T> {};\n",
                                        "template <> struct X<int>;\n",
                                        "template <typename T> T f(T);\n",
                                        "template<class T, int N>\nT f(T);\n",
                                        "enum class E { a };\n",
                                        "enum class E : unsigned { a };\n"}) {
        EXPECT_EQ(header(text), "cpp") << text;
    }
}

TEST(HeaderLanguage, WhatCAllowsStaysC) {
    for (const std::string_view text :
         {"", "int f(void);\n", "struct class { int namespace; };\n",
          "struct namespace {\n int x;\n};\n", "struct class *class_create(int template);\n",
          "typedef int class;\nclass x;\n", "struct s { int public : 1; int private : 2; };\n",
          "enum class { red };\nstruct s { enum class kind : 4; };\n",
          "static int f(int template, int n) { return template < n; }\n",
          "int x[2] = { [0] = 1 };\n[[gnu::packed]] struct s { int a; };\n",
          "static int f(int template, int *n) { return template < typename * n; }\n",
          "static int f(int template, int *n) { return template < class * n; }\n",
          "static int f(int template, int b) { return template < 'a' > b; }\n",
          "struct s { class x : public; class const y : public; };\n",
          "struct s { class x : N; class y : N + 1; };\nint f(int c) { return c ? class : x; }\n",
          "typedef int class; enum { N = 1, M = 2 }; struct S { class x : N < M; };\n",
          "#define std \"nop\"\nvoid f(int x) { asm(std :: \"r\"(x)); }\n"}) {
        EXPECT_EQ(header(text), "c") << text;
    }
}

// C23 has `std::` in an attribute's name, and any balanced tokens in its arguments.
TEST(HeaderLanguage, AnAttributeHoldsNoMarker) {
    for (const std::string_view text :
         {"[[std::string]] int x;\n", "[[std::vendor_attr]] int f(void);\n",
          "[ /* a */ [gnu::cold, std::pure]] int f(void);\n",
          "[[a::b([class X {}], std::c)]] int x;\n", "<:<:std::pure:>:> int f(void);\n",
          "[[std::half_typed"}) {
        EXPECT_EQ(header(text), "c") << text;
    }
    EXPECT_EQ(header("class [[nodiscard]] X {};\n"), "cpp");
    EXPECT_EQ(header("[[std::pure]] int f(); std::string g();\n"), "cpp");
    EXPECT_EQ(header("int x[2];\nvoid f(int a[], std::string b);\n"), "cpp");
    EXPECT_EQ(header("vector<::a> f(int x[]); std::string g();\n"), "cpp");
}

TEST(HeaderLanguage, CommentsLiteralsAndDirectivesHoldNoMarker) {
    for (const std::string_view text :
         {"/* class X { and\n std::string */\nint f(void);\n",
          "// namespace a {\nint f(void);\n",
          "// goes on \\\nclass X {\nint f(void);\n",
          "#define OPEN namespace a {\n",
          "#define OPEN \\\n  class X {\n",
          "#define OPEN \\\r\n  class X {\r\n",
          "  # define OPEN class X {\n",
          "#define A /* on\n class X { */ std::string\nint f(void);\n",
          "static const char *s = \"class X {\";\n",
          "static const char *s = \"a\\\"class X {\";\n",
          "#error don't use class X {\nint f(void);\n",
          "static char c = '\"'; /* class X { \" */\n",
          "/\\\n/ class X {\nint f(void);\n",
          "/\\\r\n* class X {\n*\\\r\n/ int f(void);\n",
          "%:define BODY class X {\n",
          "\f#define DECL class Foo {\n",
          " \v # define DECL class Foo {\n",
          "  %: define BODY \\\n class X {\n",
          "#def\\\nine BODY class X {\n",
          "#define N 1'000 /* on\n class X { */\n"}) {
        EXPECT_EQ(header(text), "c") << text;
    }
    // ... and the code after each of them is still read.
    EXPECT_EQ(header("/* it's */ class X {};\n"), "cpp");
    EXPECT_EQ(header("#error don't\nclass X {};\n"), "cpp");
    EXPECT_EQ(header("#define Q '\nclass X {};\n"), "cpp");
    EXPECT_EQ(header("#define PREFIX \"/*\"\nclass X {};\n"), "cpp");
    EXPECT_EQ(header("%:define PREFIX \"//\"\nclass X {};\n"), "cpp");
    EXPECT_EQ(header("static const char *s = \"a\\\\\n\nclass X {};\n"), "cpp");
    EXPECT_EQ(header("cla\\\nss X {};\n"), "cpp");
    EXPECT_EQ(header("static const int n = 1'000; class X {};\n"), "cpp");
    EXPECT_EQ(header("class /* why */ X // here\n{};\n"), "cpp");
}

// `extern "C"` alone is a C header made usable from C++. One whose
// `__cplusplus` block declares C++ is C++: that grammar reads the C half too,
// and the C grammar can read only the one half.
TEST(HeaderLanguage, ACplusplusBlockCountsForWhatItHolds) {
    const std::string open = "#ifdef __cplusplus\nextern \"C\" {\n#endif\nint f(int class);\n";
    const std::string close = "#ifdef __cplusplus\n}\n#endif\n";
    EXPECT_EQ(header(open + close), "c");
    EXPECT_EQ(header(open + close + "#ifdef __cplusplus\nclass X {\n int a;\n};\n#endif\n"), "cpp");
}

TEST(HeaderLanguage, ObjectiveCStaysWhereItWas) {
    EXPECT_EQ(header("#import <Foundation/Foundation.h>\n@class Bar;\n@protocol P;\n"
                     "@interface Foo : NSObject <P> {\n@public\n  int x;\n}\n"
                     "- (void)bar:(int)n;\n@end\n"),
              "c");
}

TEST(HeaderLanguage, LineEndingsAndEncodings) {
    EXPECT_EQ(header("// x\r\nclass X\r\n{\r\n};\r\n"), "cpp");
    EXPECT_EQ(header("\xEF\xBB\xBF"
                     "class X {};\n"),
              "cpp");
    EXPECT_EQ(header("\xEF\xBB\xBF"
                     "#define A class X {\n"),
              "c");
    std::string utf16 = "\xFF\xFE";
    for (const char c : std::string_view("class X {};\n")) {
        utf16 += c;
        utf16 += '\0';
    }
    EXPECT_EQ(header(utf16), "c") << "not text to the extractor in any language";
    EXPECT_EQ(header("class X {"), "cpp") << "the file ends inside the marker";
    EXPECT_EQ(header("class X"), "c");
    EXPECT_EQ(header("class \\"), "c");
    EXPECT_EQ(header("/* class X {"), "c");
    EXPECT_EQ(header("\"\\"), "c");
}

// A 4 KiB prefix would give the editor and the index different answers here.
TEST(HeaderLanguage, TheWholeTextIsRead) {
    const std::string licence = "/*\n" + std::string(100'000, 'x') + "\n*/\n";
    EXPECT_EQ(header(licence + "class X {};\n"), "cpp");
    EXPECT_EQ(header(licence + "int f(void);\n"), "c");
}

TEST(HeaderLanguage, OnlyASharedExtensionIsDecidedByItsText) {
    const auto& registry = LanguageRegistry::builtin();
    EXPECT_TRUE(registry.reads_text("a/x.h"));
    EXPECT_TRUE(registry.reads_text("a/X.H"));
    EXPECT_TRUE(registry.reads_text("bin/tool"));
    EXPECT_FALSE(registry.reads_text("a/x.c"));
    EXPECT_FALSE(registry.reads_text("a/x.hpp"));
    EXPECT_FALSE(registry.reads_text("Rakefile"));
    EXPECT_EQ(registry.detect("x.c", "class X {};\n"), registry.find("c"));
    EXPECT_EQ(registry.detect("x.hpp", "int f(void);\n"), registry.find("cpp"));
}

TEST(HeaderLanguage, ASharedExtensionMayHoldMoreThanOneDot) {
    const auto& builtin = LanguageRegistry::builtin();
    auto cpp = builtin.find("cpp")->spec();
    cpp.shared_extensions = {".d.h"};
    const LanguageRegistry registry({builtin.find("c")->spec(), cpp});
    EXPECT_TRUE(registry.reads_text("a/x.d.h"));
    EXPECT_TRUE(registry.reads_text("a/v1.x.D.h"));
    EXPECT_FALSE(registry.reads_text("a/x.h"));
    EXPECT_EQ(registry.detect("a/x.d.h", "class X {};\n"), registry.find("cpp"));
    EXPECT_EQ(registry.detect("a/v1.x.D.h", "class X {};\n"), registry.find("cpp"));
    EXPECT_EQ(registry.detect("a/x.d.h", "int f(void);\n"), registry.find("c"));
    EXPECT_EQ(registry.detect("a/x.h", "class X {};\n"), registry.find("c"));
    EXPECT_EQ(registry.detect("a/x.d.h", "class X {};\n", {{".d.h", "c"}}), registry.find("c"));
}

TEST(HeaderLanguage, AnOverrideWinsOverTheText) {
    EXPECT_EQ(header("class X {};\n", {{".h", "c"}}), "c");
    EXPECT_EQ(header("int f(void);\n", {{".h", "cpp"}}), "cpp");
}

TEST(HeaderLanguage, TwoLanguagesCannotShareOneExtension) {
    const auto& registry = LanguageRegistry::builtin();
    auto lua = registry.find("lua")->spec();
    lua.shared_extensions = {".h"};
    lua.content_markers = {"local *"};
    EXPECT_THROW(LanguageRegistry({registry.find("cpp")->spec(), lua}), ulsp::core::ConfigError);
}

TEST(ContentMarkers, AMarkerIsTwoOrMoreTokensStartingWithAWord) {
    for (const std::string bad : {"", "class", "* class", ":: std", "class  X", "class X{",
                                  " class X", "class X ", "class \"a\"", "1 2", "a // b"}) {
        EXPECT_THROW(ContentMarkers({bad}), ulsp::core::ConfigError) << '\'' << bad << '\'';
    }
    EXPECT_NO_THROW(ContentMarkers({"class * {", "std ::", "template < >"}));
    EXPECT_FALSE(ContentMarkers({}).found_in("class X {"));
    EXPECT_FALSE(ContentMarkers({"class * {"}).found_in("class 1 {"))
        << "`*` is a word, not a number";
    EXPECT_FALSE(ContentMarkers({"class * {"}).found_in("class * {")) << "nor a star";
    EXPECT_FALSE(ContentMarkers({"class {"}).found_in("class \"\" {")) << "a literal is a token";
}

} // namespace
