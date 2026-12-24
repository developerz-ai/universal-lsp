// What a C name means outside a call: macros, enumerators, globals, functions
// as values, struct fields, tags. One visible definition is certain; a local
// variable or a parameter of the name is nobody's use.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis::test;

/// `run` in main.c, the rest beside it.
Targets uses(const std::string& main, Files others = {}, const std::string& from = "run") {
    others["main.c"] = main;
    return targets(others, "main.c:" + from);
}

struct Case {
    const char* name;
    std::string source;
    Targets want;
};

void check(const std::vector<Case>& cases) {
    for (const auto& c : cases) {
        EXPECT_EQ(uses(c.source), c.want) << c.name << "\n" << c.source;
    }
}

TEST(CUses, ANameInAnExpressionIsAUse) {
    check({
        {"macro", "#define LIMIT 8\nint run(void) { return LIMIT; }\n", {"main.c:1"}},
        {"function macro",
         "#define SQUARE(x) x*x\nint run(void) { return SQUARE(2); }\n",
         {"main.c:1"}},
        {"enumerator", "enum color { RED };\nint run(void) { return RED; }\n", {"main.c:1"}},
        {"typedef enumerator",
         "typedef enum { ON } sw;\nint run(void) { return ON; }\n",
         {"main.c:1"}},
        {"enumerator in a struct",
         "struct s {\n  enum { A } k;\n};\nint run(void) { return A; }\n",
         {"main.c:2"}},
        {"global", "int count;\nint run(void) { return count; }\n", {"main.c:1"}},
        {"global written", "int count;\nvoid run(void) { count = 1; }\n", {"main.c:1"}},
        {"global counted", "int count;\nvoid run(void) { count++; }\n", {"main.c:1"}},
        {"static", "static int count;\nint run(void) { return count + 1; }\n", {"main.c:1"}},
        {"array size",
         "#define N 4\nint run(void) { char b[N * 2]; return b[0]; }\n",
         {"main.c:1"}},
        {"case label",
         "enum { A };\nint run(int x) { switch (x) { case A: return 1; } return 0; }\n",
         {"main.c:1"}},
    });
}

TEST(CUses, AFunctionIsUsedAsAValue) {
    check({
        {"address", "int on(int);\nvoid run(void) { int (*f)(int) = &on; f(1); }\n", {"main.c:1"}},
        {"argument",
         "int on(int);\nvoid add(void *);\nvoid run(void) { add(on); }\n",
         {"main.c:1", "main.c:2"}},
        {"called through", "int (*hook)(int);\nvoid run(void) { hook(1); }\n", {"main.c:1"}},
    });
    // A table of callbacks is the variable's use, outside any function.
    EXPECT_EQ(uses("int on(int);\nint off(int);\nint (*table[])(int) = {on, off};\n", {}, "table"),
              (Targets{"main.c:1", "main.c:2"}));
}

TEST(CUses, ACallMayPassMoreThanAFunctionNames) {
    check({
        {"variadic",
         "int log(const char *f, ...);\nvoid run(void) { log(\"%d %d\", 1, 2); }\n",
         {"main.c:1"}},
        {"variadic, defined",
         "int log(const char *f, ...) { return 0; }\nvoid run(void) { log(\"%d\", 1); }\n",
         {"main.c:1"}},
        {"variadic, too few",
         "int log(int a, int b, ...);\nvoid run(void) { log(1); }\n",
         {"? main.c:1"}},
        {"old style",
         "int add(a, b) int a, b; { return a + b; }\nint run(void) { return add(1, 2); }\n",
         {"main.c:1"}},
        {"too many", "int one(int a);\nint run(void) { return one(1, 2); }\n", {"? main.c:1"}},
    });
}

TEST(CUses, ALocalNameIsNobodysUse) {
    check({
        {"local", "int count;\nint run(void) { int count = 1; return count; }\n", {}},
        {"written", "static int p;\nvoid run(void) { char *p; p = 0; p++; }\n", {}},
        {"parameter", "int count;\nint run(int count) { return count; }\n", {}},
        {"old style", "int count;\nint run(count) int count; { return count; }\n", {}},
        {"loop", "int i;\nvoid run(void) { for (int i = 0; i < 3; i++) { } }\n", {}},
        {"called", "int hook(int);\nvoid run(int (*hook)(int)) { hook(1); }\n", {}},
        {"label", "int done;\nvoid run(void) { goto done; done:; }\n", {}},
        {"after its block",
         "int n;\nint run(void) { { int n = 1; n++; } return n; }\n",
         {"main.c:1"}},
        {"extern in a body", "int n;\nint run(void) { extern int n; return n; }\n", {"main.c:1"}},
    });
}

TEST(CUses, AFieldIsTheStructsOwn) {
    const std::string two = "struct a { int n; };\nstruct b { int n; };\n";
    check({
        {"read", two + "int run(struct b *x) { return x->n; }\n", {"main.c:2"}},
        {"written", two + "void run(struct a x) { x.n = 1; }\n", {"main.c:1"}},
        {"counted", two + "void run(struct a *x) { x->n++; }\n", {"main.c:1"}},
        {"designated", two + "void run(void) { struct b x = {.n = 1}; }\n", {"main.c:2"}},
        {"literal", two + "void run(void) { (void)(struct a){.n = 1}; }\n", {"main.c:1"}},
        {"offsetof", two + "int run(void) { return offsetof(struct b, n); }\n", {"main.c:2"}},
        {"unknown receiver",
         two + "int run(void) { return get()->n; }\n",
         {"? main.c:1", "? main.c:2"}},
    });
}

// `struct stat` and `stat` are two names.
TEST(CUses, ATagIsNoFunctionAndNoTypedef) {
    EXPECT_EQ(uses("struct stat { int n; };\nint stat(struct stat *s);\n"
                   "int run(void) { return stat(0); }\n"),
              (Targets{"main.c:2"}));
    EXPECT_EQ(uses("struct stat { int n; };\nint stat(struct stat *s);\n"
                   "void run(void) { struct stat s; }\n"),
              (Targets{"main.c:1"}));
    EXPECT_EQ(uses("struct node {\n int n;\n};\ntypedef struct node node;\n"
                   "void run(void) { node *a; }\n"),
              (Targets{"main.c:4"}));
    EXPECT_EQ(uses("struct node {\n int n;\n};\ntypedef struct node node;\n"
                   "void run(void) { struct node *a; }\n"),
              (Targets{"main.c:1"}));
}

// A tag is one name through the whole unit, wherever its struct is written out.
TEST(CUses, ATagNamedBeforeItsStructIsThatStruct) {
    EXPECT_EQ(uses("struct node;\nvoid run(struct node *a);\nstruct node { int n; };\n"),
              (Targets{"main.c:3"}));
    const Files others{{"node.h", "struct node { int n; };\n"}};
    EXPECT_EQ(uses("struct node;\nvoid run(struct node *a);\n#include \"node.h\"\n", others),
              (Targets{"node.h:1"}));
    EXPECT_EQ(uses("struct node;\nvoid run(struct node *a);\n", others), (Targets{"? node.h:1"}));
}

// One definition with two names (ADR 0025), or with the typedef's alone.
TEST(CUses, ATypedefNamesTheStructItWritesOut) {
    const std::string both = "typedef struct node {\n int n;\n} node;\n";
    check({
        {"by the typedef", both + "void run(void) { node *a; }\n", {"main.c:1"}},
        {"by the tag", both + "void run(void) { struct node *a; }\n", {"main.c:1"}},
        {"no tag",
         "typedef struct {\n int n;\n} pair;\nvoid run(void) { pair *a; }\n",
         {"main.c:3"}},
        {"an enum",
         "typedef enum color { RED } color;\nvoid run(void) { color a; }\n",
         {"main.c:1"}},
        {"another name beside the tag",
         "typedef struct shape {\n int n;\n} shape_t;\nvoid run(void) { shape_t *a; }\n",
         {"main.c:3"}},
    });
}

TEST(CUses, AMacroIsWhatTheUnitLastDefined) {
    check({
        {"undefined and defined again",
         "#define N 1\n#undef N\n#define N 2\nint run(void) { return N; }\n",
         {"main.c:3"}},
        {"undefined", "#define N 1\n#undef N\nint run(void) { return N; }\n", {}},
        {"defined later", "int run(void) { return N; }\n#define N 1\n", {}},
        {"a default",
         "#define N 1\n#ifndef N\n#define N 2\n#endif\nint run(void) { return N; }\n",
         {"main.c:1"}},
        {"the default itself",
         "#ifndef N\n#define N 2\n#endif\nint run(void) { return N; }\n",
         {"main.c:2"}},
        {"one of two",
         "#ifdef W\n#define N 1\n#else\n#define N 2\n#endif\n"
         "int run(void) { return N; }\n",
         {"? main.c:2", "? main.c:4"}},
        {"over a type",
         "typedef int sds;\n#define sds hisds\nvoid run(void) { sds x; }\n",
         {"main.c:2"}},
        {"name of a function macro", "#define min(a, b) a\nint run(int min) { return min; }\n", {}},
    });
}

TEST(CUses, AnIncludeShowsItAndNothingElseDoes) {
    const Files headers{{"a.h", "#define LIMIT 1\nextern int count;\nenum { RED };\n"},
                        {"b.h", "#define LIMIT 2\nextern int count;\nenum { RED };\n"}};
    EXPECT_EQ(uses("#include \"a.h\"\nint run(void) { return LIMIT + count + RED; }\n", headers),
              (Targets{"a.h:1", "a.h:2", "a.h:3"}));
}

TEST(CUses, AVariableIsOneWithItsDeclaration) {
    EXPECT_EQ(uses("#include \"a.h\"\nint run(void) { return count; }\n",
                   {{"a.h", "extern int count;\n"},
                    {"b.h", "extern int count;\n"},
                    {"count.c", "#include \"a.h\"\n#include \"b.h\"\nint count = 0;\n"}}),
              (Targets{"a.h:1"}));
}

TEST(CUses, ADirectiveAsksAboutMacros) {
    EXPECT_EQ(uses("#define DEBUG 1\nint DEBUG_;\nvoid run(void) {\n#ifdef DEBUG\n#endif\n"
                   "#if defined(DEBUG)\n#endif\n}\n"),
              (Targets{"main.c:1"}));
}

TEST(CUses, AMacrosBodyUsesWhatItNames) {
    const std::string head = "enum { RED };\nint paint(int);\nint count;\n#define OTHER 1\n";
    EXPECT_EQ(uses(head + "#define PAINT(x) paint((x) + RED + OTHER)\n", {}, "PAINT"),
              (Targets{"main.c:1", "main.c:2", "main.c:4"}));
    // A local variable where the macro is used comes before the global.
    EXPECT_EQ(uses(head + "#define COUNT() count\n", {}, "COUNT"), (Targets{"? main.c:3"}));
    // Its parameters, what it declares, labels and pasted names are none.
    EXPECT_EQ(
        uses(head + "#define M(paint) do { int count = paint; goto RED; } while (0)\n", {}, "M"),
        (Targets{}));
    EXPECT_EQ(uses(head + "#define M(x) x##RED\n", {}, "M"), (Targets{}));
    // Where it is defined, the other branch is not read.
    EXPECT_EQ(uses("#ifdef SYSTEM\n#define POSIX(x) SYSTEM(x)\n#else\n#define SYSTEM(x) x\n"
                   "#endif\n",
                   {}, "POSIX"),
              (Targets{"? main.c:4"}));
}

TEST(CUses, AnIncludeGuardIsNoDefinition) {
    EXPECT_EQ(uses("#include \"a.h\"\nint run(void) { return A; }\n",
                   {{"a.h", "#ifndef A_H\n#define A_H\n#define A 1\n#endif\n"}}),
              (Targets{"a.h:3"}));
}

// As in C++ (CppUses): whatever a function returns, its body is its own.
TEST(CUses, AFunctionReturningAPointerHasItsBody) {
    for (const std::string head :
         {"char *run(void)", "char **run(void)", "char ***run(void)", "int (*run(void))(int)"}) {
        EXPECT_EQ(uses("int g(void);\n" + head + " { g(); }\n"), Targets{"main.c:1"}) << head;
    }
}

// Whatever is around it, the name in a declarator is what is declared.
TEST(CUses, ANameInsideItsDeclaratorIsDefined) {
    for (const std::string declarator :
         {"%", "*%", "***%", "%[2][3][4]", "*%[2]", "(*%)(int)", "*(*%)(int)", "**(*%)(int)",
          "(*%[4])(int)", "(*(*%)(int))(int)"}) {
        const auto named = [&](const std::string& name) {
            auto out = declarator;
            return out.replace(out.find('%'), 1, name);
        };
        EXPECT_EQ(uses("typedef char " + named("shape") + ";\nvoid run(void) { shape s; }\n"),
                  Targets{"main.c:1"})
            << declarator;
        EXPECT_EQ(uses("char " + named("held") + ";\nvoid run(void) { use(held); }\n"),
                  Targets{"main.c:1"})
            << declarator;
        EXPECT_EQ(uses("struct s {\n  char " + named("held") +
                       ";\n};\nvoid run(struct s *p) { use(p->held); }\n"),
                  (Targets{"main.c:1", "main.c:2"}))
            << declarator;
    }
}

} // namespace
