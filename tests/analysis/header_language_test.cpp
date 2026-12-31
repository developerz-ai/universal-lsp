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

TEST(HeaderLanguage, ATemplatedBaseIsCpp) {
    for (const std::string_view text :
         {"struct D : Base<T> {\n};\n", "class D : Base<T> {};\n", "struct D : ns::Base<int> {};\n",
          "class D : Base<T>, Other {};\n", "struct D : Base<A, B> {};\n",
          "struct D : Pair<A, B>, Other {};\n", "class D : Pair<A, B>, Other {};\n"}) {
        EXPECT_EQ(header(text), "cpp") << text;
    }
}

// #385: the arguments may be values, calls and templates of their own.
TEST(HeaderLanguage, ATemplatedBaseWithAnyArgumentsIsCpp) {
    for (const std::string_view text :
         {"struct D : Base<4> {\n};\n", "class D : Base<16> {};\n", "struct D : Base<T, 4> {};\n",
          "struct D : Base<0x10, 1'000> {};\n", "struct D : Base<4>, Other {};\n",
          "class D : Base<T, 4>, Other {};\n", "struct D : Base<-1> {};\n",
          "struct D : Base<sizeof(int)> {};\n", "struct D : Base<Pair<A, B>, 2> {};\n",
          "struct D : Base<A, B, C> {};\n", "struct D : Base<> {};\n",
          "struct D : Base<(N > 1)> {};\n", "struct D : Base<T*, const U&> {};\n"}) {
        EXPECT_EQ(header(text), "cpp") << text;
    }
}

/// Whatever stands around the name and the base: no C struct has a `:` before its `{`.
TEST(HeaderLanguage, ABaseIsCppHoweverTheHeadIsWritten) {
    for (const std::string_view text :
         {"struct D final : Base<4> { int v; };\n", "class D final : private Base<4> {\n};\n",
          "struct D : private Base<4> {\n};\n", "struct D : virtual Base<4>, Other<5> {\n};\n",
          "struct D : ::ns::Base<4> {\n};\n", "struct D : Base<4>::Inner {\n};\n",
          "struct D : Base<N{3}> {\n};\n", "struct EXPORT_API D : Base<4> {\n};\n",
          "struct alignas(8) D : Base<4> {\n};\n",
          "struct __attribute__((packed)) D : Base<4> {\n};\n", "struct D<3> : Base<4> {\n};\n",
          "struct D : Base<(1 > 0)> {\n};\n", "struct D : Base<'x'> {\n};\n",
          "struct D final : Base {\n};\n", "struct D : private Base {\n};\n",
          "class API D final : protected virtual a::B, C {\n};\n"}) {
        EXPECT_EQ(header(text), "cpp") << text;
    }
}

/// What C has a `struct`, a `:` and a `{` in, in this order.
TEST(HeaderLanguage, AColonOfAnotherStatementStaysC) {
    for (const std::string_view text :
         {"struct s { unsigned a : 4; };\n", "struct s { struct t *p; unsigned a : 4; } x = {0};\n",
          "static int f(int n) { switch (n) { case sizeof(struct s): do { n--; } while (n); } }\n",
          "static struct s f(int c, struct s a) { return c ? a : (struct s){0}; }\n",
          "static void f(int c) { struct s x = c ? g() : (struct s){0}; }\n",
          "static void f(void) { struct s a, b; again: do { g(&a); } while (b.n); }\n",
          "#define F(x) 0\nstatic int f(void) { if (_Generic(x, struct s: 1, default: 0)) { } }\n",
          "static int f(int n) { return n ? sizeof(struct s) : n; }\nstruct t { int a; };\n"}) {
        EXPECT_EQ(header(text), "c") << text;
    }
}

/// Starts of a marker and nothing else: read once, not once for each start.
TEST(HeaderLanguage, AFileOfStructHeadsIsReadInTime) {
    std::string text;
    for (int i = 0; i < 20'000; ++i) {
        text += "struct a : b : ";
    }
    EXPECT_EQ(header(text), "c");
}

// A bit-field's width may compare: `class x : N < M;` is C.
TEST(HeaderLanguage, ABitFieldThatComparesStaysC) {
    for (const std::string_view text :
         {"typedef unsigned class; struct S { class x : 1 < 2; };\n",
          "enum { N, M };\ntypedef unsigned class; struct S { class x : N < M; };\n",
          "typedef unsigned class; struct S { class x : N < M, y : 1; };\n",
          "typedef unsigned class; struct S { class x : N < M > K; };\n",
          "typedef unsigned class; struct S { class x : N < M, y, z; };\n",
          "typedef unsigned class; struct S { class x : N < 4; };\nstruct T { int y; };\n",
          "typedef unsigned class; struct S { class x : 1 < 2 > 0, y : 1; };\n",
          "typedef unsigned class; struct S { class x : N < (M > 1), y : 1; };\n"}) {
        EXPECT_EQ(header(text), "c") << text;
    }
}

TEST(HeaderLanguage, ConstructsOnlyCppHasMakeItCpp) {
    for (const std::string_view text :
         {"namespace a {\n}\n", "namespace a::b { int f(); }\n", "inline namespace v1 {\n}\n",
          "using namespace a;\n", "class X {\n};\n", "class API X {\n};\n", "class X final {};\n",
          "class X : public Y {};\n", "class X : public ::a::Y {};\n",
          "struct Base { int x; };\nstruct Derived : Base {};\n", "class X : a::Y {};\n",
          "struct X : virtual Y {\n};\n", "struct X : public Y {};\n", "std::string f();\n",
          "template <> struct X<int>;\n", "template <typename T> T f(T);\n",
          "template<class T, int N>\nT f(T);\n", "enum class E { a };\n",
          "enum class E : unsigned { a };\n"}) {
        EXPECT_EQ(header(text), "cpp") << text;
    }
}

// Godot's basis.h and print_string.h: no `class X {`, no namespace, no template. In C nothing
// a type begins with is followed by a reference, a template's arguments or a path, and no
// function by `const`.
TEST(HeaderLanguage, AReferenceOrAConstMemberMakesItCpp) {
    for (const std::string_view text :
         {"class Text;\nstruct [[nodiscard]] Basis {\n  Basis inverse() const { return *this; "
          "}\n};\n",
          "struct X {\n  bool operator==(int n) const {\n    return n == 1;\n  }\n};\n",
          "class String;\nextern void print_line(const String &p_string);\n",
          "void f(const String& s);\n", "int f(const Span<Variant> &p_vars);\n",
          "void f(const ns::Text *t);\n"}) {
        EXPECT_EQ(header(text), "cpp") << text;
    }
}

// A plain `struct` whose methods could not be renamed: read as C, it has none.
TEST(HeaderLanguage, AMemberThatNoStructOfCHasMakesItCpp) {
    for (const std::string_view text :
         {"struct Till {\n  virtual int open(int n) const;\n  virtual ~Till() = default;\n};\n",
          "struct Till {\n  virtual ~Till() {}\n};\n",
          "struct Till {\n  Till() = default;\n};\n",
          "struct Till {\n  virtual void open();\n};\n",
          "struct Till {\n  virtual unsigned open() = 0;\n};\n",
          "struct Till {\n  virtual Desk &desk();\n};\n",
          "struct Till {\n  virtual bool open();\n};\n",
          "struct Till {\n  virtual const char *name();\n};\n",
          "struct Till {\n  int n;\n  int open(int n) const;\n};\n",
          "struct Till {\n  int n;\n  bool shut(void (*f)(int), int n) const;\n};\n",
          "struct Till {\n  Money total() const;\n};\n",
          "struct Till {\n  mutable int n;\n};\n",
          "struct Till {\n  int n;\n  friend class Desk;\n};\n",
          "struct Till {\n  int n;\n  friend int low(Till);\n};\n",
          "struct Till {\n  int n;\n  bool operator<(Till);\n};\n",
          "struct Till {\n  int n;\n  bool operator==(Till);\n};\n",
          "struct Till {\n  int n;\n  explicit operator bool();\n};\n",
          "void low(int &n);\n",
          "struct Till;\nvoid low(struct Till &till);\n",
          "void low(char *const = 0);\n"}) {
        EXPECT_EQ(header(text), "cpp") << text;
    }
}

// The same words are names in C, and what a header writes for both languages stays C.
TEST(HeaderLanguage, AWordOfCppThatIsANameStaysC) {
    for (const std::string_view text :
         {"struct s { int virtual; int mutable, friend; int explicit : 1; };\n",
          "typedef int virtual;\nvirtual f(virtual x, virtual *y);\nvirtual const z;\n",
          "typedef int friend;\nstruct s { friend x; friend *y; struct friend *z; };\n",
          "static int f(int virtual, int friend) { return virtual & friend; }\n",
          "static int f(int operator, int n) { return operator == n || operator < n; }\n",
          "static void f(int *x, int delete) { *x = delete; }\n",
          "extern bool operator, explicit(int);\nstatic bool operator = 1;\n",
          "#ifndef __cplusplus\n#define noexcept\n#define override\n#endif\n"
          "void f(void) noexcept;\nint g(int a) override;\n",
          "static int f(int n) { switch (n) { default: ; } return (unsigned)n & 1; }\n",
          "int f(int a) __attribute__((const));\nint g(int (*h)(int const), int const);\n",
          "struct s { int a; };\nint f(struct s *a);\n"
          "static unsigned long g(void) { return sizeof(struct s) & 7; }\n",
          "struct s { LIST_ENTRY(s) next; int DECLARED(a, 4); };\nint *const p, q;\n"}) {
        EXPECT_EQ(header(text), "c") << text;
    }
}

TEST(HeaderLanguage, WhatCAllowsStaysC) {
    for (const std::string_view text :
         {"",
          "int f(void);\n",
          "struct [[nodiscard]] s {\n  int a;\n};\n",
          "int f(int const *a, const int b);\nstatic int g(int a) { return (const int)a < 1; }\n",
          "static int f(const int a, int b) { return a & b && a < b; }\n",
          "static int f(void) { return sizeof(const int) & 4; }\n",
          "static int f(void) { return *(int const){1}; }\n",
          "struct class { int namespace; };\n",
          "struct namespace {\n int x;\n};\n",
          "struct class *class_create(int template);\n",
          "typedef int class;\nclass x;\n",
          "struct s { int public : 1; int private : 2; };\n",
          "enum class { red };\nstruct s { enum class kind : 4; };\n",
          "static int f(int template, int n) { return template < n; }\n",
          "int x[2] = { [0] = 1 };\n[[gnu::packed]] struct s { int a; };\n",
          "static int f(int template, int *n) { return template < typename * n; }\n",
          "static int f(int template, int *n) { return template < class * n; }\n",
          "static int f(int template, int b) { return template < 'a' > b; }\n",
          "struct s { class x : public; class const y : public; };\n",
          "struct s { class x : N; class y : N + 1; };\nint f(int c) { return c ? class : x; }\n",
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

TEST(ContentMarkers, ThreeDotsAreTheRestOfAStatement) {
    const ContentMarkers markers({"class < ... > {"});
    for (const std::string text : {"class < > {", "class < 4 > {", "class < a < b > , 'c' > {"}) {
        EXPECT_TRUE(markers.found_in(text)) << text;
    }
    for (const std::string text :
         {"class < 4 > ;", "class < 4 ; > {", "class < { } > {", "class < } > {", "class < 4"}) {
        EXPECT_FALSE(markers.found_in(text)) << text;
    }
    EXPECT_THROW(ContentMarkers({"class ..."}), ulsp::core::ConfigError);
    // Nothing but starts of a marker: each looks ahead a bounded way.
    std::string starts;
    for (int i = 0; i < 20'000; ++i) {
        starts += "class < ";
    }
    EXPECT_FALSE(markers.found_in(starts));
}

} // namespace
