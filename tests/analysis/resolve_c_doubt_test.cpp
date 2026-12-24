// Where a C or C++ name only looks like a use of the definition called that: the edge is
// a candidate, or there is none. What the compiler would settle stays certain.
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
    std::string from = "run";
};

void check_c(const std::vector<Case>& cases) {
    for (const auto& c : cases) {
        EXPECT_EQ(uses(c.source, {}, c.from), c.want) << c.name << "\n" << c.source;
    }
}

void check_cpp(const std::vector<Case>& cases) {
    for (const auto& c : cases) {
        EXPECT_EQ(targets_in(c.source, "main.cpp:" + c.from), c.want) << c.name << "\n" << c.source;
    }
}

// C before 1999 lets a function be called undeclared, and nothing else be used so.
TEST(CDoubt, AnUndeclaredNameThatIsReadIsNoCertainFunction) {
    const Files other{{"tool/other.c", "int entry(void) { return 1; }\n"}};
    EXPECT_EQ(uses("int run(void) { return entry(); }\n", other), Targets{"tool/other.c:1"});
    EXPECT_EQ(uses("int run(void) { return !entry; }\n", other), Targets{"? tool/other.c:1"});
    EXPECT_EQ(uses("void run(void) { EACH(entry, head) { use(!entry); } }\n", other),
              Targets{"? tool/other.c:1"});
    EXPECT_EQ(uses("#define CHECK() if (entry) return\n", other, "CHECK"),
              Targets{"? tool/other.c:1"});
}

// `int (open)(void);` declares `open`, out of a macro's reach. Lua's API is written so.
TEST(CDoubt, APrototypeInParenthesesDeclaresItsFunction) {
    const Files lua{
        {"lib.h", "typedef struct S S;\nint (open_base) (S *s);\nint (*hook) (S *s);\n"},
        {"base.c", "#include \"lib.h\"\nint open_base (S *s) { return 0; }\n"}};
    EXPECT_EQ(uses("#include \"lib.h\"\nint (*table[])(S *) = {open_base};\n", lua, "table"),
              (Targets{"lib.h:1", "lib.h:2"}));
    EXPECT_EQ(uses("#include \"lib.h\"\nint run(S *s) { return open_base(s); }\n", lua),
              (Targets{"lib.h:1", "lib.h:2"}));
}

// A macro is not expanded in what it makes.
TEST(CDoubt, AMacroIsNoUseOfItself) {
    check_c({
        {"a call",
         "void *grab(int n);\n#define grab(n) (track(), grab(n))\n",
         {"main.c:1"},
         "grab"},
        {"a value", "int limit;\n#define limit (limit + 1)\n", {"? main.c:1"}, "limit"},
        {"nothing else is called that", "#define A B(A)\n#define B(x) x\n", {"main.c:2"}, "A"},
    });
}

// The file a macro names is not known, and may define anything again.
TEST(CDoubt, AnIncludeNobodyCanReadLeavesNoMacroBeforeItCertain) {
    const std::string use = "int run(void) { return N; }\n";
    check_c({
        {"before it", "#define N 1\n#include CONFIG_H\n" + use, {"? main.c:1"}},
        {"after it", "#include CONFIG_H\n#define N 1\n" + use, {"main.c:2"}},
        {"after it once more",
         "#define N 1\n#include CONFIG_H\n#undef N\n#define N 2\n" + use,
         {"main.c:4"}},
        // As an `#undef` there would be.
        {"if at all",
         "#define N 1\n#ifdef CONFIG_H\n#include CONFIG_H\n#endif\n" + use,
         {"main.c:1"}},
        {"a directive's",
         "#define N 1\n#include CONFIG_H\nvoid run(void) {\n#ifdef N\n#endif\n}\n",
         {"? main.c:1"}},
    });
}

// What a macro makes another name of is no use of the global called that.
TEST(CDoubt, ANameAMacroMakesAnotherOfIsNoUse) {
    const std::string head = "struct s { int port; };\nint port;\nint next(void);\n";
    const auto with = [&](const std::string& macro, const std::string& use) {
        return head + "#define " + macro + "\nint run(void *p) { " + use + " }\n";
    };
    check_c({
        {"a member", with("GET(o, f) ((o)->f)", "return GET(p, port);"), {"main.c:4"}},
        {"a member with a dot", with("GET(o, f) (o).f", "return GET(*p, port);"), {"main.c:4"}},
        {"pasted", with("MY(x) my_##x", "return MY(port);"), {"main.c:4"}},
        {"a string", with("NAME(x) #x", "puts(NAME(port));"), {"main.c:4"}},
        {"offsetof", // the grammar has no `struct s` there: a bare `s`
         with("AT(t, m) offsetof(t, m)", "return AT(struct s, port);"),
         {"? main.c:1", "main.c:4"}},
        {"declared", with("LET(x) int x = 0", "LET(port); return 1;"), {"main.c:4"}},
        {"its call", with("ON(o, f) (o)->f", "return ON(p, next());"), {"main.c:4"}},
        {"used as it is", with("INC(x) ((x) + 1)", "return INC(port);"), {"main.c:2", "main.c:4"}},
        {"used and spelled",
         with("LOG(x) log(#x, x)", "LOG(port); return 1;"),
         {"main.c:2", "main.c:4"}},
        {"not used", with("UNUSED(x)", "UNUSED(port); return 1;"), {"main.c:2", "main.c:4"}},
        {"another argument",
         with("GET(o, f) (o)->f", "return GET(port, x);"),
         {"main.c:2", "main.c:4"}},
        {"a function's",
         head + "int id(int);\nint run(void) { return id(port); }\n",
         {"main.c:2", "main.c:4"}},
        {"every further one",
         with("ALL(f, ...) f(#__VA_ARGS__)", "ALL(next, 1, port); return 1;"),
         {"main.c:3", "main.c:4"}},
    });
}

TEST(CDoubt, AMacroHandsANameOnToAnother) {
    const std::string head = "struct s { struct s *next; };\nint next(void);\n"
                             "#define TAKE(o, f) ((o)->f)\n#define SAME(x) (x)\n";
    check_c({
        {"that takes a member",
         head + "#define EACH(v, f) for (; v; v = TAKE(v, f))\n"
                "void run(void *p) { EACH(p, next) { } }\n",
         {"main.c:5"}},
        {"that gives it back",
         head + "#define TWICE(x) SAME(x)\nvoid run(void) { TWICE(next); }\n",
         {"main.c:2", "main.c:5"}},
        {"another argument of it",
         head + "#define BOTH(x) CHECK(x, #x)\n#define CHECK(x, text) ((x) || fail(text))\n"
                "void run(void) { BOTH(next); }\n",
         {"main.c:2", "main.c:5"}},
        {"itself, in a cycle",
         head +
             "#define PING(x) PONG(x)\n#define PONG(x) PING(x)\nvoid run(void) { PING(next); }\n",
         {"main.c:2", "main.c:5"}},
        {"in a macro's body", head + "#define AFTER(c) TAKE(c, next)\n", {"main.c:3"}, "AFTER"},
    });
}

TEST(CDoubt, MacrosThatDisagreeLeaveACandidate) {
    EXPECT_EQ(uses("int port;\n#ifdef A\n#define GET(x) #x\n#else\n#define GET(x) x\n#endif\n"
                   "int run(void) { return GET(port); }\n"),
              (Targets{"? main.c:1", "? main.c:3", "? main.c:5"}));
    // One this file is not seen to read may be the one.
    EXPECT_EQ(uses("int port;\nint run(void) { return GET(port); }\n",
                   {{"other.h", "#define GET(x) #x\n"}}),
              (Targets{"? main.c:1", "? other.h:1"}));
}

// A `}` ends what its block declares.
TEST(CDoubt, ANameEndsWithItsBlock) {
    check_c({
        {"enumerator",
         "enum { A = 1 };\nint run(void) {\n  { enum { A = 5 }; }\n  return A;\n}\n",
         {"main.c:1"}},
        {"enumerator in it",
         "enum { A = 1 };\nint run(void) {\n  { enum { A = 5 };\n    return A; }\n}\n",
         {"main.c:3"}},
        {"typedef",
         "typedef int T;\nvoid run(void) {\n  { typedef long T; }\n  T x;\n}\n",
         {"main.c:1"}},
        {"tag",
         "struct T { int n; };\nvoid run(void) {\n  { struct T { int m; }; }\n  struct T x;\n}\n",
         {"main.c:1"}},
        {"the innermost",
         "void run(void) {\n  enum { A };\n  {\n    enum { A };\n    use(A);\n  }\n}\n",
         {"main.c:4"}},
        {"a variable nearer",
         "int run(void) {\n  enum { A };\n  { int A = 2; return A; }\n}\n",
         {}},
        {"a constant nearer than a variable",
         "int run(int A) {\n  { enum { A };\n    return A; }\n}\n",
         {"main.c:2"}},
        {"another function's",
         "enum { A };\nvoid other(void) { enum { A }; }\nint run(void) { return A; }\n",
         {"main.c:1"}},
        {"a member of a local type",
         "void run(void) {\n  { struct T { int n; }; struct T x; x.n = 1; }\n}\n",
         {"main.c:2"}},
    });
}

TEST(CDoubt, ANameEndsWithItsBlockInCpp) {
    check_cpp({
        {"enumerator",
         "enum { A = 1 };\nint run() {\n  { enum { A = 5 }; }\n  return A;\n}\n",
         {"main.cpp:1"}},
        {"class",
         "struct T { int n; };\nvoid run() {\n  { struct T { int m; }; }\n  T x;\n}\n",
         {"main.cpp:1"}},
        {"class in it",
         "struct T { int n; };\nvoid run() {\n  { struct T { int m; };\n    T x; }\n}\n",
         {"main.cpp:3"}},
        {"function",
         "int f(int);\nint run() {\n  { int f(int); }\n  return f(1);\n}\n",
         {"main.cpp:1"}},
        {"in a lambda",
         "struct T {};\nvoid run() {\n  auto g = [] { struct T {}; };\n  T x;\n}\n",
         {"main.cpp:1"}},
    });
}

// C++ looks a bare name of a class template up in no base its parameters decide.
TEST(CDoubt, ABareNameIsNotLookedUpInADependentBase) {
    const std::string head = "int count;\nint help(int);\ntemplate <class T> struct B {\n"
                             "  int count;\n  int help(int);\n};\n";
    check_cpp({
        {"read",
         head + "template <class T> struct D : B<T> { int f() { return count; } };\n",
         {"main.cpp:1"},
         "D::f"},
        {"called",
         head + "template <class T> struct D : B<T> { int f() { return help(1); } };\n",
         {"main.cpp:2"},
         "D::f"},
        {"through this",
         head + "template <class T> struct D : B<T> { int f() { return this->count; } };\n",
         {"main.cpp:4"},
         "D::f"},
        {"another base's",
         head + "struct C { int count; };\n"
                "template <class T> struct D : B<T>, C { int f() { return count; } };\n",
         {"main.cpp:7"},
         "D::f"},
        {"no parameter in it",
         head + "template <class T> struct D : B<int> { int f() { return count; } };\n",
         {"main.cpp:4"},
         "D::f"},
        {"no template",
         head + "struct D : B<int> { int f() { return count; } };\n",
         {"main.cpp:4"},
         "D::f"},
        {"a class in a template",
         head + "template <class T> struct O { struct D : B<T> { int f() { return count; } }; };\n",
         {"main.cpp:1"},
         "O::D::f"},
        {"a class after a template",
         head + "struct T {};\ntemplate <class T> struct O {};\n"
                "struct D : B<T> { int f() { return count; } };\n",
         {"main.cpp:4"},
         "D::f"},
        {"a class after a template in a template",
         head + "template <class T> struct O {\n  template <class T> void g();\n"
                "  struct D : B<T> { int f() { return count; } };\n};\n",
         {"main.cpp:1"},
         "O::D::f"},
        {"a number",
         "int count;\ntemplate <int N> struct B { int count; };\n"
         "template <int N> struct D : B<N> { int f() { return count; } };\n",
         {"main.cpp:1"},
         "D::f"},
        {"nothing else is called that",
         "template <class T> struct B { int count; };\n"
         "template <class T> struct D : B<T> { int f() { return count; } };\n",
         {"? main.cpp:1"},
         "D::f"},
    });
}

// A header of one default macro guards nothing: the macro is what it is for.
TEST(CDoubt, AHeaderOfOneDefaultHasNoGuard) {
    const auto of = [](const std::string& header) {
        return uses("#include \"v.h\"\nint run(void) { return use(V); }\n", {{"v.h", header}});
    };
    EXPECT_EQ(of("#ifndef V\n#define V \"1.2\"\n#endif\n"), Targets{"v.h:2"});
    EXPECT_EQ(of("/* v */\n#ifndef V\n#define V \"1.2\" // it\n/* no more */\n#endif\n"),
              Targets{"v.h:3"});
    // With no `(` after it, and nothing else called that: `LIST(V)`.
    EXPECT_EQ(of("#ifndef V\n#define V(a) \\\n  a\n#endif\n"), Targets{"v.h:2"});
    // Guards, with a body or none.
    EXPECT_EQ(of("#ifndef V\n#define V\n#endif\n"), Targets{});
    EXPECT_EQ(of("#ifndef V\n#define V 1\nint f(void);\n#endif\n"), Targets{});
}

// `.a.b = 1` sets `b` of the type of `a`.
TEST(CDoubt, EveryNameOfADesignatorIsAUse) {
    const std::string head = "struct addr { int host; int port[2]; };\n"
                             "struct o { struct addr addr; struct addr all[2]; };\n";
    check_c({
        {"a path",
         head + "void run(void) { struct o c = {.addr.host = 3}; }\n",
         {"main.c:1", "main.c:2"}},
        // Known limit: of what an array field has, the facts say nothing.
        {"an element",
         head + "void run(void) { struct o c = {.all[1].host = 3}; }\n",
         {"? main.c:1", "main.c:2"}},
        {"a list",
         head + "void run(void) { struct o c = {.addr = {.host = 3}}; }\n",
         {"main.c:1", "main.c:2"}},
        {"a list after a path",
         head + "struct p { struct o o; };\n"
                "void run(void) { struct p c = {.o.addr = {.host = 3}}; }\n",
         {"main.c:1", "main.c:2", "main.c:3"}},
    });
}

// `return {.port = 1};` sets the member of what the function around it returns.
TEST(CDoubt, AListReturnedIsOfTheFunctionsType) {
    const std::string head = "struct opts {\n  int port;\n};\nstruct other { int port; };\n";
    const Targets both{"main.cpp:1", "main.cpp:2"};
    check_cpp({
        {"in a block", head + "opts run(int n) { if (n) { return {.port = 1}; } }\n", both},
        {"in a handler", head + "opts run() { try { } catch (int) { return {.port = 1}; } }\n",
         both},
        {"after a lambda",
         head + "opts run() { auto f = [] { return 1; }; return {.port = f()}; }\n", both},
        {"in a lambda, which does not say",
         head + "opts run() { auto f = [] { return {.port = 1}; }; }\n",
         {"? main.cpp:2", "? main.cpp:4", "main.cpp:1"}},
        {"after another function",
         head + "other first() { return {.port = 1}; }\nopts run() { return {.port = 1}; }\n",
         both},
    });
}

} // namespace
