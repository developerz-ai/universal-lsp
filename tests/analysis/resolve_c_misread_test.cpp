// What the grammar reads as a definition and is none, for want of a preprocessor: the
// words of a macro's use, of a branch, of a macro's text behind a comment. Such a row
// takes the calls of the function around it, and every use of its name.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;
using namespace ulsp::analysis::test;

/// `from` in the one file, `main.c` or `main.cpp`.
Targets uses(const std::string& source, const std::string& path = "main.c",
             const std::string& from = "run") {
    return targets(Files{{path, source}}, path + ":" + from);
}

/// Whether anything in the file is defined as `name`, in whatever.
bool defined(const std::string& source, const std::string& name,
             const std::string& path = "main.c") {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    load(g, {{path, source}});
    return std::ranges::any_of(g.dump_edges(), [&](const std::string& edge) {
        return edge.find(" -contains[") != std::string::npos &&
               (edge.ends_with(":" + name) || edge.ends_with("." + name));
    });
}

TEST(CMisread, AMacroBeforeABlockIsNoFunctionInTheFunction) {
    const std::string source = "#define dispatch(o) switch (o)\n"
                               "#define OP(i) ((i) & 7)\n"
                               "void step(void);\n"
                               "void run(int i) {\n"
                               "  dispatch (OP(i)) {\n"
                               "    case 1: step(); break;\n"
                               "  }\n"
                               "}\n";
    for (const std::string path : {"main.c", "main.cpp"}) {
        EXPECT_FALSE(defined(source, "run.OP", path)) << path;
        EXPECT_FALSE(defined(source, "run::dispatch", path)) << path;
        EXPECT_EQ(uses(source, path), (Targets{path + ":1", path + ":2", path + ":3"})) << path;
    }
    // A class in a function has its constructor there, and that has the calls in it.
    const std::string local = "void step(void);\n"
                              "void run() {\n"
                              "  struct S { S(int) { step(); } };\n"
                              "  EACH(int x, xs) { step(); }\n"
                              "}\n";
    EXPECT_FALSE(defined(local, "run::EACH", "main.cpp"));
    EXPECT_EQ(uses(local, "main.cpp"), Targets{"main.cpp:1"});
    EXPECT_EQ(uses(local, "main.cpp", "run::S::S"), Targets{"main.cpp:1"});
}

TEST(CMisread, ABranchAfterADirectiveIsNoFunction) {
    const std::string source = "void step(void);\n"
                               "int run(int e) {\n"
                               "  if (e == 1)\n"
                               "    return 1;\n"
                               "#if defined(COMPAT)\n"
                               "  else if (e == 2) {\n"
                               "    step();\n"
                               "  }\n"
                               "#endif\n"
                               "  return 0;\n"
                               "}\n";
    for (const std::string path : {"main.c", "main.cpp"}) {
        EXPECT_FALSE(defined(source, "if", path)) << path;
        EXPECT_EQ(uses(source, path), Targets{path + ":1"}) << path;
    }
}

TEST(CMisread, ACommentInAMacrosTextLeavesItItsName) {
    const std::string source = "int save(int);\n"
                               "int restore(int);\n"
                               "#define keep(n, p)  \\\n"
                               "  grow(n, \\\n"
                               "    int t = save(p),  /* save 'p' */ \\\n"
                               "    p = restore(t))  /* restore 'p' */\n"
                               "struct s {\n"
                               "  int p;\n"
                               "};\n"
                               "int run(struct s* v) { return v->p; }\n"
                               "void use(int q) { keep(1, q); }\n";
    for (const std::string path : {"main.c", "main.cpp"}) {
        EXPECT_FALSE(defined(source, "p", path) && !defined(source, "keep", path)) << path;
        EXPECT_EQ(uses(source, path), (Targets{path + ":7", path + ":8"})) << path;
        EXPECT_EQ(uses(source, path, "use"), Targets{path + ":3"}) << path;
    }
    EXPECT_EQ(uses(source, "main.c", "keep"), (Targets{"main.c:1", "main.c:2"}));
    // In C++ the scopes where the macro is used come first.
    EXPECT_EQ(uses(source, "main.cpp", "keep"), (Targets{"? main.cpp:1", "? main.cpp:2"}));
}

TEST(CMisread, AnApiMacroBeforeANameInParenthesesLeavesItItsName) {
    const std::string source = "typedef long Int;\n"
                               "API Int (get)(int a);\n"
                               "API const Int (peek) (int a);\n"
                               "API int (first)(int a);\n"
                               "long run(void) { return get(1) + peek(2) + first(3); }\n";
    for (const std::string path : {"main.c", "main.cpp"}) {
        EXPECT_EQ(uses(source, path), (Targets{path + ":2", path + ":3", path + ":4"})) << path;
    }
}

TEST(CMisread, AnOperatorOfTheLanguageIsNoFunction) {
    EXPECT_FALSE(
        defined("template <typename To, typename From, ENABLE(sizeof(To) > sizeof(From))>\n"
                "To cast(From f) { return To(f); }\n",
                "sizeof", "main.cpp"));
}

/// docs/analysis/known-limits.md: `constexpr size_t LIMIT = 4;` reads the same.
TEST(CMisread, PinnedABareMacroBehindAVariableIsTakenForIt) {
    const std::string source = "int n UNUSED = 1;\nint run(void) { return n; }\n";
    for (const std::string path : {"main.c", "main.cpp"}) {
        EXPECT_TRUE(defined(source, "UNUSED", path)) << path;
        EXPECT_FALSE(defined(source, "n", path)) << path;
    }
}

/// jemalloc's `HOOK_EPILOGUE` (src/hook.c), alone on a line behind another.
TEST(CMisread, AMacroThatIsAStatementIsUsedWhateverIsAround) {
    const std::string source = "static int busy;\n"
                               "#define UNLOCK busy = 0;\n"
                               "#define LEAVE busy = 2;\n"
                               "void step(int n);\n"
                               "void run(int *n) {\n"
                               "  *n = 2;\n"
                               "  UNLOCK\n"
                               "  LEAVE\n"
                               "}\n"
                               "void other(int *n) {\n"
                               "  UNLOCK\n"
                               "  step(1);\n"
                               "}\n";
    for (const std::string path : {"main.c", "main.cpp"}) {
        EXPECT_EQ(uses(source, path), (Targets{path + ":2", path + ":3"})) << path;
        EXPECT_EQ(uses(source, path, "other"), (Targets{path + ":2", path + ":4"})) << path;
    }
}

// neovim's globals.h: `EXTERN pos_T saved_cursor INIT( = { 0, 0, 0 });`.
TEST(CMisread, AMacroThatStartsAVariableWithBracesLeavesItItsName) {
    const std::string source = "#define INIT(...)\n"
                               "typedef struct {\n"
                               "  int line;\n"
                               "} pos_T;\n"
                               "extern pos_T cursor INIT( = { 0, 0 });\n"
                               "extern pos_T all[] INIT( = { { 0 }, { .line = 1 } });\n"
                               "int run(void) { return cursor.line + all[0].line; }\n";
    EXPECT_EQ(uses(source), (Targets{"main.c:3", "main.c:5", "main.c:6"}));
}

// C23's `auto it = get(n);` was a type `it`, and a function `get` in the function that has it.
TEST(CMisread, AVariableHasTheTypeOfItsValue) {
    const std::string source = "struct far { int port; };\n"
                               "struct main { int port; };\n"
                               "struct main it;\n"
                               "struct far *get(int n) { return 0; }\n";
    for (const std::string declared :
         {"auto it = get(n);", "const auto it = get(n);", "static auto it = get(n);",
          "auto *it = get(n);", "auto it /* far */ = get(n);", "auto one = get(n); auto it = one;",
          "for (auto it = get(n); it;)"}) {
        const auto whole = source + "int run(int n) { " + declared + " return it->port; }\n";
        EXPECT_FALSE(defined(whole, "run.get")) << declared;
        EXPECT_EQ(uses(whole), (Targets{"main.c:1", "main.c:4"})) << declared;
    }
}

/// neovim's `Boolean magic DictKey(sm);` (src/nvim/api/keysets_defs.h), clang's `GUARDED_BY`.
TEST(CMisread, AMacroBehindAFieldLeavesItItsName) {
    const std::string source = "#define KEY(x)\n"
                               "#define DictKey(x)\n"
                               "typedef struct {\n"
                               "  int magic KEY(sm);\n"
                               "  int smart DictKey(sc);\n"
                               "} Opts;\n"
                               "int run(Opts *o) { return o->magic + o->smart; }\n";
    EXPECT_EQ(uses(source), (Targets{"main.c:4", "main.c:5", "main.c:6"}));
    EXPECT_EQ(uses(source, "main.c", "Opts.magic"), Targets{"main.c:1"});
    EXPECT_EQ(uses(source, "main.c", "Opts.smart"), Targets{"main.c:2"});
    EXPECT_FALSE(defined(source, "Opts.KEY"));
    const std::string guarded = "#define GUARDED_BY(x)\n#define REQUIRES(x)\n"
                                "class Till {\n"
                                "  Mutex mu_;\n"
                                "  int sum_ GUARDED_BY(mu_);\n"
                                "  void add() REQUIRES(mu_) { sum_ = 1; }\n"
                                "};\n";
    EXPECT_EQ(uses(guarded, "main.cpp", "Till::sum_"), (Targets{"main.cpp:1", "main.cpp:4"}));
    EXPECT_EQ(uses(guarded, "main.cpp", "Till::add"),
              (Targets{"main.cpp:2", "main.cpp:4", "main.cpp:5"}));
    EXPECT_FALSE(defined(guarded, "Till::GUARDED_BY", "main.cpp"));
}

} // namespace
