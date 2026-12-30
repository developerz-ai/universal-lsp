// C (plugins/c/plugin.lua `types`): names inside nested declarators, each
// with the type its declarators make of the declaration's (`*p`, `p[3]`,
// `(*f)(int)`), members through `.` and `->`, typedefs, what a function or a
// prototype returns — and what must stay unknown: literals, casts, a name a
// conditional declares, a typedef of a function or an array.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

const std::string kStore = "struct store_ops { int (*get)(struct store *s, const char *key); };\n"
                           "struct store {\n"
                           "  const struct store_ops *ops;\n"
                           "  struct store *next, *items[4];\n"
                           "  int hits;\n"
                           "};\n"
                           "typedef struct cache { struct store *backing; } cache_t;\n"
                           "typedef struct store *store_ref;\n"
                           "typedef int (*compare_fn)(int, int);\n"
                           "struct store *store_open(const char *path);\n";

/// The type of `needle` in a function with a few parameters.
std::string in_function(const std::string& body, std::string_view needle, std::size_t shift = 0) {
    const std::string source = kStore +
                               "int use(struct store *given, cache_t c, store_ref r,\n"
                               "        struct store **many, int (*cb)(int)) {\n" +
                               body + "\n  return 0;\n}\n";
    return test::type_at(test::infer_text("c", source), source, needle, shift);
}

TEST(TypesC, ANameHasWhatItsDeclaratorsMakeOfTheType) {
    EXPECT_EQ(in_function("struct store *x = given;", "x ="), "store");
    EXPECT_EQ(in_function("struct store x;", "x;"), "store");
    EXPECT_EQ(in_function("struct store *a = given, *x[2];", "x["), "store[]");
    EXPECT_EQ(in_function("struct store *a = given, x;", "x;"), "store");
    EXPECT_EQ(in_function("int (*x)(int) = cb;", "x)"), "int (unknown)");
    EXPECT_EQ(in_function("void *x = many;", "many;"), "store") << "a pointer reads as its target";
}

TEST(TypesC, AMemberIsReadThroughDotAndArrow) {
    EXPECT_EQ(in_function("void *x = given->next;", "next;"), "store");
    EXPECT_EQ(in_function("void *x = given->next->hits;", "hits;"), "int");
    EXPECT_EQ(in_function("void *x = c.backing;", "backing;"), "store");
    EXPECT_EQ(in_function("void *x = given->items[1];", "items["), "store[]");
    EXPECT_EQ(in_function("void *x = given->ops;", "ops;"), "store_ops");
    EXPECT_EQ(in_function("void *x = given->ops->get;", "get;"), "int (unknown, unknown)");
    EXPECT_EQ(in_function("void *x = (*given).next;", "next;"), "store");
    EXPECT_EQ(in_function("void *x = (&c)->backing;", "backing;"), "store");
}

TEST(TypesC, ACallbackVariableReadsItsInitializer) {
    // `int (*cb)(void) = s->run;` declares a variable, not a prototype.
    EXPECT_EQ(in_function("int (*x)(struct store *, const char *) = given->ops->get;", "ops->"),
              "store_ops");
    EXPECT_EQ(in_function("int (*x)(struct store *, const char *) = given->ops->get;", "x)"),
              "int (unknown, unknown)");
    EXPECT_EQ(in_function("int (*x[2])(int) = { cb, cb };", "cb,"), "int (unknown)");
}

TEST(TypesC, ATypedefNamesItsType) {
    EXPECT_EQ(in_function("void *x = c.backing;", "c."), "cache");
    EXPECT_EQ(in_function("void *x = r->hits;", "r->"), "store");
    EXPECT_EQ(in_function("compare_fn x;", "x;"), "<none>")
        << "a typedef of a function pointer is not read";
}

TEST(TypesC, AStructWithoutATagIsATypeToo) {
    EXPECT_EQ(in_function("typedef struct { struct store *in; } pair;\n  pair p;\n"
                          "  void *x = p.in;",
                          "p.in"),
              "pair");
    EXPECT_EQ(in_function("typedef struct { struct store *in; } pair;\n  pair p;\n"
                          "  void *x = p.in;",
                          "in;\n  return"),
              "store");
    EXPECT_EQ(in_function("typedef struct { struct store *in; } *ref;\n  ref p;\n"
                          "  void *x = p->in->hits;",
                          "in->"),
              "store");
    EXPECT_EQ(in_function("struct { union { struct store *in; int n; }; } p;\n"
                          "  void *x = p.in->hits;",
                          "in->"),
              "store");
}

TEST(TypesC, AFunctionGivesWhatItsDeclarationSays) {
    EXPECT_EQ(in_function("void *x = store_open(\"p\")->next;", "next;"), "store");
    const std::string text = kStore + "static struct store *top(struct store *s) { return s; }\n"
                                      "int (*pick(void))(int) { return 0; }\n"
                                      "void f(void) { void *x = top(0)->next; }\n";
    const auto in = test::infer_text("c", text);
    EXPECT_EQ(test::type_at(in, text, "next; }"), "store");
    EXPECT_EQ(test::type_at(in, text, "top("), "store (store)");
    EXPECT_EQ(test::type_at(in, text, "pick("), "int (unknown) (void)")
        << "a function giving a function, spelled as C declares none";
}

TEST(TypesC, LiteralsAndCastsAreUnknown) {
    EXPECT_EQ(in_function("void *x = 1;", "1;"), "<none>");
    EXPECT_EQ(in_function("void *x = (struct store *)0;", "(struct"), "<none>");
}

TEST(TypesC, ANameUnderAConditionalIsUnknown) {
    // Which branch holds is the build's: neither type is proven.
    EXPECT_EQ(in_function("#ifdef BIG\n  struct store *x = given;\n#else\n"
                          "  cache_t *x = 0;\n#endif\n  struct store *y = x;",
                          "x;", 0),
              "<none>");
}

TEST(TypesC, ANameAOneBranchConditionalDeclaresIsUnknown) {
    // Without FEATURE, `given` is still the parameter: neither type is proven.
    EXPECT_EQ(in_function("#ifdef FEATURE\n  cache_t *given = 0;\n#endif\n"
                          "  void *x = given->next;",
                          "given->", 0),
              "<none>");
    EXPECT_EQ(in_function("#if FEATURE\n  cache_t *given = 0;\n#endif\n"
                          "  void *x = given->next;",
                          "given->", 0),
              "<none>");
}

TEST(TypesC, AnIncludeGuardIsRead) {
    const std::string text = "#ifndef STORE_H\n#define STORE_H\n" + kStore +
                             "struct store *shared;\n#endif\n"
                             "void f(void) { void *x = shared->next; }\n";
    EXPECT_EQ(test::type_at(test::infer_text("c", text), text, "shared->"), "store");
}

TEST(TypesC, AnIfdefThatDefinesWhatItTestsIsNoGuard) {
    // Its branch holds only where FEATURE is defined already: not the build's way.
    const std::string text = kStore + "#ifdef FEATURE\n#define FEATURE\n"
                                      "struct store *shared;\n#endif\n"
                                      "void f(void) { void *x = shared->next; }\n";
    EXPECT_EQ(test::type_at(test::infer_text("c", text), text, "shared->"), "<none>");
}

TEST(TypesC, ADeclarationInABlockEndsWithIt) {
    EXPECT_EQ(in_function("if (given) { cache_t given; }\n  struct store *x = given;", "x ="),
              "store");
}

} // namespace
