// A `.h` is C until its text holds a construct only C++ has (plugins/cpp:
// `content_markers`). Wrong is worse than unsure: what C allows never decides.
#include "analysis/parse/language_registry.hpp"
#include "engine/core/error.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using parse::LanguageRegistry;
using ulsp::plugin::ContentMarkers;

std::string_view header(std::string_view text, const parse::DetectOverrides& overrides = {}) {
    const auto* lang = LanguageRegistry::builtin().detect("include/x.h", text, overrides);
    return lang == nullptr ? "<none>" : lang->id();
}

TEST(HeaderLanguage, ConstructsOnlyCppHasMakeItCpp) {
    for (const std::string_view text :
         {"namespace a {\n}\n", "namespace a::b { int f(); }\n", "inline namespace v1 {\n}\n",
          "using namespace a;\n", "class X {\n};\n", "class API X {\n};\n", "class X final {};\n",
          "class X : public Y {};\n", "struct X : public Y {};\n", "std::string f();\n",
          "template <> struct X<int>;\n", "template <typename T> T f(T);\n",
          "template<class T, int N>\nT f(T);\n", "enum class E { a };\n",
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
          "int x[2] = { [0] = 1 };\n[[gnu::packed]] struct s { int a; };\n"}) {
        EXPECT_EQ(header(text), "c") << text;
    }
}

TEST(HeaderLanguage, CommentsLiteralsAndDirectivesHoldNoMarker) {
    for (const std::string_view text :
         {"/* class X { and\n std::string */\nint f(void);\n", "// namespace a {\nint f(void);\n",
          "// goes on \\\nclass X {\nint f(void);\n", "#define OPEN namespace a {\n",
          "#define OPEN \\\n  class X {\n", "#define OPEN \\\r\n  class X {\r\n",
          "  # define OPEN class X {\n",
          "#define A /* on\n class X { */ std::string\nint f(void);\n",
          "static const char *s = \"class X {\";\n", "static const char *s = \"a\\\"class X {\";\n",
          "#error don't use class X {\nint f(void);\n",
          "static char c = '\"'; /* class X { \" */\n"}) {
        EXPECT_EQ(header(text), "c") << text;
    }
    // ... and the code after each of them is still read.
    EXPECT_EQ(header("/* it's */ class X {};\n"), "cpp");
    EXPECT_EQ(header("#error don't\nclass X {};\n"), "cpp");
    EXPECT_EQ(header("#define Q '\nclass X {};\n"), "cpp");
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
}

} // namespace
