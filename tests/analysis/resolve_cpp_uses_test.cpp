// What a C++ name means outside a call: macros, enumerators, globals, functions
// as values, fields. One visible definition is certain, scopes and shadowing
// decided as for a call; a field is certain when its object's class is known.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis::test;

struct Case {
    const char* name;
    std::string source;
    Targets want;
    std::string from = "run";
};

void check(const std::vector<Case>& cases) {
    for (const auto& c : cases) {
        EXPECT_EQ(targets_in(c.source, "main.cpp:" + c.from), c.want) << c.name << "\n" << c.source;
    }
}

TEST(CppUses, ANameInAnExpressionIsAUse) {
    check({
        {"macro", "#define SQUARE(x) x*x\nint run() { return SQUARE(2); }\n", {"main.cpp:1"}},
        {"object macro", "#define LIMIT 8\nint run() { return LIMIT; }\n", {"main.cpp:1"}},
        {"constant", "constexpr int kWide = 8;\nint run() { return kWide * 2; }\n", {"main.cpp:1"}},
        {"namespace constant",
         "namespace a {\nconst int kWide = 8;\nint run() { return kWide; }\n}\n",
         {"main.cpp:2"},
         "a::run"},
        {"qualified constant",
         "namespace a {\nconst int kWide = 8;\n}\nint run() { return a::kWide; }\n",
         {"main.cpp:2"}},
        {"global", "int count;\nvoid run() { count = 1; }\n", {"main.cpp:1"}},
        {"global counted", "int count;\nvoid run() { ++count; }\n", {"main.cpp:1"}},
        {"enumerator", "enum Color { Red };\nint run() { return Red; }\n", {"main.cpp:1"}},
        {"address", "int on(int);\nvoid run() { auto f = &on; }\n", {"main.cpp:1"}},
        {"argument",
         "int on(int);\nvoid add(int (*)(int));\nvoid run() { add(on); }\n",
         {"main.cpp:1", "main.cpp:2"}},
    });
}

// #383: a name anywhere in an array's bound.
TEST(CppUses, AnArrayBoundIsAUse) {
    check({
        {"alone", "constexpr int kN = 8;\nvoid run() { char b[kN]; }\n", {"main.cpp:1"}},
        {"sum", "constexpr int kN = 8;\nvoid run() { char b[kN + 1]; }\n", {"main.cpp:1"}},
        {"path",
         "namespace a {\nconstexpr int kN = 8;\n}\nvoid run() { char b[2 * a::kN]; }\n",
         {"main.cpp:2"}},
        {"cast",
         "constexpr int kN = 8;\nvoid run() { char b[static_cast<int>(kN)]; }\n",
         {"main.cpp:1"}},
        {"new",
         "constexpr int kN = 8;\nvoid run() { auto* b = new char[kN + 1]; }\n",
         {"main.cpp:1"}},
        {"template argument",
         "constexpr int kN = 8;\ntemplate <int N> struct Grid {};\nvoid run() { Grid<kN> g; }\n",
         {"main.cpp:1", "main.cpp:2"}},
    });
}

TEST(CppUses, ALocalNameIsNobodysUse) {
    check({
        {"local", "int count;\nint run() { int count = 1; return count; }\n", {}},
        {"written", "int count;\nvoid run() { int count; count = 1; count++; }\n", {}},
        {"parameter", "int count;\nint run(int count) { return count; }\n", {}},
        {"binding",
         "int a;\nstruct P { int x, y; };\nint run(P p) { auto [a, b] = p; return a; }\n",
         {"main.cpp:2"}},
        {"lambda", "int n;\nvoid run() { auto f = [](int n) { return n; }; }\n", {}},
        {"template parameter", "int N;\ntemplate <int N> int run() { return N; }\n", {}},
    });
}

TEST(CppUses, AFieldIsItsClasssOwn) {
    const std::string two = "struct A { int n; };\nstruct B { int n; };\n";
    check({
        {"read", two + "int run(B& b) { return b.n; }\n", {"main.cpp:2"}},
        {"written", two + "void run(A* a) { a->n = 1; }\n", {"main.cpp:1"}},
        {"counted", two + "void run(A* a) { a->n++; }\n", {"main.cpp:1"}},
        {"own",
         two + "struct C {\n int n;\n int run() { return n; }\n};\n",
         {"main.cpp:4"},
         "C::run"},
        {"this",
         two + "struct C {\n int n;\n void run() { this->n = 1; }\n};\n",
         {"main.cpp:4"},
         "C::run"},
        {"initialized",
         two + "struct C {\n int n;\n C(int n) : n(n) {}\n};\n",
         {"main.cpp:4"},
         "C::C"},
        {"designated", two + "void run() { B b{.n = 1}; }\n", {"main.cpp:2"}},
        {"inherited",
         two + "struct D : A { int run() { return n; } };\n",
         {"main.cpp:1"},
         "D::run"},
        {"untyped", two + "int run() { return get().n; }\n", {"? main.cpp:1", "? main.cpp:2"}},
        {"called",
         "struct H {\n int (*on)(int);\n};\nvoid run(H& h) { h.on(1); }\n",
         {"main.cpp:1", "main.cpp:2"}},
    });
}

TEST(CppUses, AnAliasIsFoundByItsName) {
    check({
        {"using", "using Id = unsigned;\nvoid run() { Id x; }\n", {"main.cpp:1"}},
        {"typedef", "typedef unsigned Id;\nvoid run() { Id x; }\n", {"main.cpp:1"}},
        {"in a class",
         "struct S {\n using Id = int;\n void run() { Id x; }\n};\n",
         {"main.cpp:2"},
         "S::run"},
    });
}

TEST(CppUses, AMacroIsReplacedBeforeAnyScopeIsAsked) {
    check({
        {"over a function",
         "int f(int);\n#define f(x) x\nint run() { return f(1); }\n",
         {"main.cpp:2"}},
        {"not called", "int f(int);\n#define f(x) x\nauto run() { return &f; }\n", {"main.cpp:1"}},
        {"undefined again",
         "int f(int);\n#define f(x) x\n#undef f\nint run() { return f(1); }\n",
         {"main.cpp:1"}},
        {"maybe",
         "int f(int);\n#ifdef W\n#define f(x) x\n#endif\nint run() { return f(1); }\n",
         {"? main.cpp:1", "? main.cpp:3"}},
    });
}

// `CALL(close(fd))` in `close`: the function itself, or what the macro makes of the name.
TEST(CppUses, ACallOfItselfInAMacrosArgumentIsWhatTheMacroMakesOfIt) {
    // `int F::dup(` uses the class F, a line above the method that is not meant.
    const std::string own = "struct F {\n  int dup(int); };\nint F::dup(int fd) { return ";
    check({
        {"recursion",
         "#define CHECK(x) if (!(x)) fail()\nint fib(int n) { CHECK(fib(n - 1)); }\n",
         {"main.cpp:1", "main.cpp:2"},
         "fib"},
        {"not a macro",
         "int id(int);\nint fib(int n) { return id(fib(n - 1)); }\n",
         {"main.cpp:1", "main.cpp:2"},
         "fib"},
        {"global",
         "#define CALL(f) ::f\n" + own + "CALL(dup(fd)); }\n",
         {"main.cpp:1", "main.cpp:2"},
         "F::dup"},
        {"global, declared",
         "#define CALL(f) ::f\nint dup(int);\n" + own + "CALL(dup(fd)); }\n",
         {"main.cpp:1", "main.cpp:2", "main.cpp:3"},
         "F::dup"},
        {"pasted",
         "#define CALL(f) _##f\n" + own + "CALL(dup(fd)); }\n",
         {"main.cpp:1", "main.cpp:2"},
         "F::dup"},
        {"behind the macro's own path",
         "#define CALL(f) f\n" + own + "::CALL(dup(fd)); }\n",
         {"main.cpp:1", "main.cpp:2"},
         "F::dup"},
    });
}

// `API X(int n) : n_(n)`: the grammar has no place for `API` (prefix_macros.hpp).
TEST(CppUses, AMacroBeforeADeclarationLeavesItWhole) {
    const std::string source = "#define API\nstruct A { int n; };\nstruct X {\n"
                               "  API X(int n) : a_{n}, b_(n) { f(); }\n  API void f();\n"
                               "  A a_;\n  int b_;\n};\n";
    EXPECT_EQ(targets_in(source, "main.cpp:X::X"),
              (Targets{"main.cpp:1", "main.cpp:5", "main.cpp:6", "main.cpp:7"}));
    // In front of a member's declaration it is the class's use; a field's type is the field's.
    EXPECT_EQ(targets_in(source, "main.cpp:X"), Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in(source, "main.cpp:X::a_"), Targets{"main.cpp:2"});
    EXPECT_EQ(targets_in("#define API\nAPI int run() { return 1; }\n"), Targets{"main.cpp:1"});
}

// Its body is the function's, however many `*` and `&` its result has: what it calls is not
// the class's or the file's, and `Info* Suite::get()` is the class's `get`.
TEST(CppUses, AFunctionReturningAPointerOrAReferenceHasItsBody) {
    for (const std::string result : {"S ", "S* ", "S& ", "S&& ", "const S** ", "S*** ", "S*& "}) {
        const std::string head = "struct S {\n  " + result + "run();\n};\nint g();\n";
        EXPECT_EQ(targets_in(head + result + "S::run() { g(); }\n", "main.cpp:S::run"),
                  (Targets{"main.cpp:1", "main.cpp:4"}))
            << result;
        EXPECT_EQ(targets_in(head + result + "run() { g(); }\n"),
                  (Targets{"main.cpp:1", "main.cpp:4"}))
            << result;
        EXPECT_EQ(targets_in("int g();\nstruct S {\n  " + result + "run() { g(); }\n};\n",
                             "main.cpp:S::run"),
                  (Targets{"main.cpp:1", "main.cpp:2"}))
            << result;
    }
    const std::string hook = "int g();\nstruct S {\n  int (*run())(int); };\n";
    EXPECT_EQ(targets_in(hook + "int (*S::run())(int) { g(); }\n", "main.cpp:S::run"),
              (Targets{"main.cpp:1", "main.cpp:2"}));
}

// A parameter is one to the end of its declarator, body or none.
TEST(CppUses, AParameterInATrailingReturnTypeIsNoClass) {
    const std::string arg = "struct arg { int value; };\n";
    for (const std::string end : {";\n", " { return 1; }\n"}) {
        EXPECT_EQ(targets_in(arg + "auto run(int arg) -> decltype(arg)" + end), Targets{}) << end;
    }
    EXPECT_EQ(
        targets_in(arg + "auto other(int arg) -> int;\nauto run(int n) -> decltype(arg{});\n"),
        Targets{"main.cpp:1"});
}

} // namespace
