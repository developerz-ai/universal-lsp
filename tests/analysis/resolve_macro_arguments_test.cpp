// What a name in the argument of `f(...)` means: a use of what is called that, unless `f`
// is, at that place, a macro that makes something else of it.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

namespace {

using namespace ulsp::analysis;
using namespace ulsp::analysis::test;

Targets uses(const std::string& main, Files others = {}, const std::string& from = "run") {
    others["main.c"] = main;
    return targets(others, "main.c:" + from);
}

const std::string kPort = "int port(void);\n";
const Files kOther{{"other.h", "#define show(x) #x\n#define check(x) my_##x\n"}};

// A header nobody includes says nothing of this file's `show`.
TEST(MacroArguments, AMacroTheUnitDoesNotReadIsNotTheFunction) {
    EXPECT_EQ(uses(kPort + "int show(int);\nint run(void) { return show(port()); }\n", kOther),
              (Targets{"main.c:1", "main.c:2"}));
    EXPECT_EQ(uses("#include \"show.h\"\nint run(void) { return show(port()); }\n",
                   {{"other.h", kOther.at("other.h")}, {"show.h", kPort + "int show(int);\n"}}),
              (Targets{"show.h:1", "show.h:2"}));
    // C++: a member, and one of the namespace around.
    const std::string calls = "int port();\nstruct A { int show(int); int go() { return "
                              "show(port()); } };\nnamespace n { int check(int); int run() { "
                              "return check(port()); } }\n";
    EXPECT_EQ(targets({{"main.cpp", calls}, *kOther.begin()}, "main.cpp:A::go"),
              (Targets{"main.cpp:1", "main.cpp:2"}));
    EXPECT_EQ(targets({{"main.cpp", calls}, *kOther.begin()}, "main.cpp:n::run"),
              (Targets{"main.cpp:1", "main.cpp:3"}));
}

// With nothing here called that, it may be the macro after all: a candidate.
TEST(MacroArguments, AMacroTheUnitDoesNotReadMayBeWhatIsMissing) {
    EXPECT_EQ(uses(kPort + "int run(void) { return show(port()); }\n", kOther),
              (Targets{"? main.c:1", "? other.h:1"}));
    EXPECT_EQ(uses(kPort + "int run(void) { return twice(port()); }\n",
                   {{"other.h", "#define twice(x) ((x) + (x))\n"}}),
              (Targets{"? other.h:1", "main.c:1"}));
}

// It is a macro from its `#define` to its `#undef`.
TEST(MacroArguments, AMacroIsOneWhereItIsInEffect) {
    const auto at = [](const std::string& before, const std::string& after) {
        return uses(kPort + "int show(int);\n" + before +
                    "int run(void) { return show(port()); }\n" + after);
    };
    EXPECT_EQ(at("", "#define show(x) #x\n"), (Targets{"main.c:1", "main.c:2"}));
    EXPECT_EQ(at("#define show(x) #x\n", ""), Targets{"main.c:3"});
    EXPECT_EQ(at("#define show(x) #x\n#undef show\n", ""), (Targets{"main.c:1", "main.c:2"}));
    EXPECT_EQ(at("#define show(x) #x\n#undef show\n#define show(x) (x)\n", ""),
              (Targets{"main.c:1", "main.c:5"}));
    // Under an `#if` it may be either.
    const auto either = at("#ifdef TEXT\n#define show(x) #x\n#endif\n", "");
    EXPECT_NE(std::ranges::find(either, "? main.c:1"), either.end())
        << ::testing::PrintToString(either);
}

// So is one it hands the name on to, whose place is the use too, not the macro's body.
TEST(MacroArguments, AMacroHandsANameToTheOneInEffect) {
    const std::string wrap = kPort + "#define wrap(x) show(x)\n";
    EXPECT_EQ(uses(wrap + "#define show(x) #x\nint run(void) { return wrap(port()); }\n"),
              Targets{"main.c:2"});
    EXPECT_EQ(uses(wrap + "int show(int);\nint run(void) { return wrap(port()); }\n", kOther),
              (Targets{"main.c:1", "main.c:2"}));
    EXPECT_EQ(uses(wrap + "#define show(x) #x\nint run(void) { return wrap(port()); }\n"
                          "#undef show\n#define show(x) (x)\n"
                          "int again(void) { return wrap(port()); }\n",
                   {}, "again"),
              (Targets{"main.c:1", "main.c:2"}));
    // The body of a macro is read where that one is used: what comes later counts.
    EXPECT_EQ(uses("struct s { int port; };\nint port;\n#define GET(p) FIELD(p, port)\n"
                   "#define FIELD(p, f) ((p)->f)\n",
                   {}, "GET"),
              Targets{"main.c:4"});
}

// `goto x`, `x:` and `struct x`: whatever else is called that is not meant.
TEST(MacroArguments, ALabelAndATagAreNoUseOfTheOrdinaryName) {
    const std::string error = "void error(const char *m) {}\n";
    EXPECT_EQ(uses(error + "#define TRY(c, label) do { if (!(c)) goto label; } while (0)\n"
                           "int run(int x) { TRY(x, error); return 0; error: return 1; }\n"),
              Targets{"main.c:2"});
    EXPECT_EQ(uses(error + "#define HERE(label) label: (void)0\n"
                           "int run(int x) { HERE(error); return 1; }\n"),
              Targets{"main.c:2"});
    for (const std::string tag : {"struct", "union", "enum"}) {
        EXPECT_EQ(uses("int node(void);\n#define SZ(x) sizeof(" + tag +
                       " x)\nint run(void) { return SZ(node); }\n"),
                  Targets{"main.c:2"})
            << tag;
    }
    // `c ? x : y` has no label, `case x:` neither.
    EXPECT_EQ(uses("int port;\n#define OR(c, x) ((c) ? x : 0)\n"
                   "int run(int c) { return OR(c, port); }\n"),
              (Targets{"main.c:1", "main.c:2"}));
    EXPECT_EQ(uses("enum { PORT };\n#define ON(x) case x: return 1\n"
                   "int run(int c) { switch (c) { ON(PORT); } return 0; }\n"),
              (Targets{"main.c:1", "main.c:2"}));
}

/// `levels` rows of three macros, each of which hands its argument to all of the next row,
/// and `uses` functions that call one of the first.
std::uint64_t examined(int levels, int uses) {
    std::string code = kPort;
    for (int l = 0; l < levels; ++l) {
        for (const char* macro : {"a", "b", "c"}) {
            code += std::string("#define ") + macro + std::to_string(l) + "(x)";
            for (const char* to : {"a", "b", "c"}) {
                code += l + 1 == levels ? " #x" : " " + (to + std::to_string(l + 1)) + "(x)";
            }
            code += "\n";
        }
    }
    for (int u = 0; u < uses; ++u) {
        code += "int run" + std::to_string(u) + "(void) { return a0(port()); }\n";
    }
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    load(g, {{"main.c", code}});
    EXPECT_EQ(targets(g, "main.c:run0"), Targets{"main.c:2"}) << levels;
    return g.resolver().stats().candidates_examined;
}

// A macro is asked once what it makes of an argument, not once for each way to it (3^levels),
// nor again for each use.
TEST(MacroArguments, AMacroIsAskedOnce) {
    const auto few = examined(5, 1);
    EXPECT_GT(few, 0U);
    EXPECT_LE(examined(20, 1), few * 5);
    const auto one = examined(20, 10);
    EXPECT_LE(examined(20, 100) - one, one * 2); // what a use costs besides
}

} // namespace
