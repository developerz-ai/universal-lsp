// What a C or C++ file costs grows with its length, whatever shape it has: long `#elif`
// chains, designators, parameter lists, open classes, nested `#if`s. Counted in steps
// (steps.hpp) at N and at 8 N. Each was a loop over all there was before (N * N or worse), or
// asked one thing again on every way that leads to it (a power of N).
#include "analysis/parse/enum_macros.hpp"
#include "analysis/parse/prefix_macros.hpp"
#include "project.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace {

using namespace ulsp::analysis;

constexpr int kFew = 250;

void grows_with_its_input(const std::function<std::string(int)>& source,
                          const std::function<void(const std::string&)>& work, int few = kFew) {
    const auto cost = [&](int n) {
        const auto text = source(n);
        return ulsp::test::steps_of([&] { work(text); });
    };
    EXPECT_LE(ulsp::test::growth(cost, few), ulsp::test::linear);
}

/// With its long lines: a text that is passed over costs next to nothing, and shows no growth.
void extract_as(std::string_view language, const std::string& text) {
    const auto facts =
        test::extract(language, text, parse::LanguageRegistry::builtin(), test::kParseAnything);
    EXPECT_EQ(facts.skip, ulsp::analysis::extract::SkipReason::none);
}

void extract(const std::string& text) {
    extract_as("c", text);
}

void extract_cpp(const std::string& text) {
    extract_as("cpp", text);
}

void resolve(const std::string& text) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"main.c", text}});
}

/// What the references of a file cost to look up, its extraction left out.
std::uint64_t steps_to_resolve(const std::string& text) {
    const auto facts =
        std::make_shared<const ulsp::analysis::extract::FileFacts>(test::extract("cpp", text));
    resolve::Resolver resolver{parse::LanguageRegistry::builtin()};
    (void)resolver.upsert("main.cpp", resolve::in_memory(facts));
    const auto taken = ulsp::test::steps_of([&] { resolver.resolve([](auto, auto) {}); });
    EXPECT_TRUE(resolver.cut_short().empty());
    return taken;
}

std::string repeated(int n, const std::function<std::string(int)>& one) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        out += one(i);
    }
    return out;
}

// Which branch of a chain a place is in, asked for every line of the macro by every use.
// Uses stay ten: lines times uses is the work there is.
TEST(CppSteps, AChainOfElifs) {
    grows_with_its_input(
        [](int n) {
            return "#if B == 0\n" +
                   repeated(n,
                            [](int i) {
                                return "#define PIN " + std::to_string(i) +
                                       "\n#elif B == " + std::to_string(i + 1) + "\n";
                            }) +
                   "#endif\n" + repeated(10, [](int i) {
                       return "int f" + std::to_string(i) + "(void) { return PIN; }\n";
                   });
        },
        resolve);
}

// The receiver of each is all of the path before it, as far as one is followed: 700, so that both
// sizes are longer than that.
TEST(CppSteps, APathOfDesignators) {
    grows_with_its_input(
        [](int n) {
            return "struct s { int a; };\nstruct s x = {" + repeated(n, [](int) { return ".a"; }) +
                   " = 1};\n";
        },
        extract, 700);
}

// `return {.a = 1};` makes what the function around it returns, however deep it stands.
TEST(CppSteps, ReturnsInNestedBlocks) {
    grows_with_its_input(
        [](int n) {
            return "struct s { int a; };\ns f() {\n" +
                   repeated(n, [](int) { return "{ return {.a = 1};\n"; }) +
                   repeated(n, [](int) { return "}\n"; }) + "}\n";
        },
        extract_cpp, 700);
}

// Whether a base names a parameter of a template around its class.
TEST(CppSteps, ClassesInATemplateOfManyParameters) {
    grows_with_its_input(
        [](int n) {
            return "template <" +
                   repeated(n, [](int i) { return "class T" + std::to_string(i) + ",\n"; }) +
                   "class T> struct Out {\n" +
                   repeated(
                       n,
                       [](int i) { return "struct S" + std::to_string(i) + " : B<int> {};\n"; }) +
                   "};\n";
        },
        extract_cpp);
}

TEST(CppSteps, TheParametersOfAMacro) {
    grows_with_its_input(
        [](int n) {
            const auto name = [](int i) { return ", p" + std::to_string(i); };
            return "#define F(a" + repeated(n, name) + ") f(a" + repeated(n, name) + ")\n";
        },
        extract);
}

TEST(CppSteps, WhatAMacroDeclares) {
    grows_with_its_input(
        [](int n) {
            return "#define F() " +
                   repeated(n, [](int i) { return "int v" + std::to_string(i) + " = 0; "; }) + "\n";
        },
        extract);
}

TEST(CppSteps, APathInAMacro) {
    grows_with_its_input(
        [](int n) { return "#define F() " + repeated(n, [](int) { return "a::"; }) + "b\n"; },
        extract);
}

// The macro in front of a definition is looked for above each, the file's only one too.
TEST(CppSteps, DefinitionsFarBelowAMacro) {
    grows_with_its_input(
        [](int n) {
            return "API int first(void);\n" + repeated(n, [](int i) {
                       return "int f" + std::to_string(i) + "(void) { return " +
                              std::string(200, '1') + "; }\n";
                   });
        },
        extract);
}

TEST(CppSteps, NestedConditions) {
    grows_with_its_input(
        [](int n) {
            return repeated(n,
                            [](int i) {
                                const auto name = "X" + std::to_string(i);
                                return "#if " + name + "\n#define " + name + " 1\n";
                            }) +
                   repeated(n, [](int) { return "#endif\n"; });
        },
        extract);
}

// Which class body a definition is in, for what may name it: each walked up to the root when
// none was.
TEST(CppSteps, NestedNamespaces) {
    grows_with_its_input(
        [](int n) {
            return repeated(n, [](int) { return "namespace a {\n"; }) +
                   repeated(n, [](int) { return "}\n"; });
        },
        extract_cpp);
}

// Which block one is in, too: each asked every `#if` around it. 1,000, so that such a walk is over
// the bound beside all that an extraction does, half of it not in the walk's sources.
TEST(CppSteps, MembersInNestedConditions) {
    grows_with_its_input(
        [](int n) {
            return "class A {\n" +
                   repeated(n, [](int i) { return "#if X\nint f" + std::to_string(i) + "();\n"; }) +
                   repeated(n, [](int) { return "#endif\n"; }) + "};\n";
        },
        extract_cpp, 1000);
}

TEST(CppSteps, ClassesThatAreOpen) {
    grows_with_its_input(
        [](int n) {
            return repeated(n, [](int i) { return "class C" + std::to_string(i) + " {\n"; }) +
                   repeated(n, [](int) { return "FOO X(1);\n"; });
        },
        [](const std::string& text) { (void)parse::prefix_macros(text); }, 1000);
}

// One that starts a variable has braces, and what is behind one may ask for the next.
TEST(CppSteps, MacrosThatDoNotClose) {
    for (const std::string one :
         {"int a FOO( = {\n", "int a FOO( = f() {\n", "int a FOO( = {{\n",
          "int a FOO( = {struct a, {\n", "int a FOO( = {}\n", "} int a FOO( = \n"}) {
        grows_with_its_input(
            [&](int n) { return repeated(n, [&](int) { return one; }); },
            [](const std::string& text) { EXPECT_TRUE(parse::prefix_macros(text).empty()); }, 1000);
    }
}

// Each is given up where the next one starts, and not looked for to the end of the text.
TEST(CppSteps, MalformedEnumMacros) {
    for (const std::string one : {"typedef NS_ENUM(int);\n", "typedef NS_ENUM(int;\n",
                                  "typedef NS_ENUM(int, A\n", "NS_OPTIONS(x[{\n"}) {
        grows_with_its_input(
            [&](int n) { return repeated(n, [&](int) { return one; }); },
            [](const std::string& text) { EXPECT_TRUE(parse::enum_macros(text).empty()); });
    }
}

/// `layers` of `width` classes, each with all of the layer below for its bases, and a name
/// used in a class on top that none of them has.
std::string lattice(int width) {
    constexpr int layers = 6;
    const auto name = [](int layer, int i) {
        return "L" + std::to_string(layer) + "_" + std::to_string(i);
    };
    const auto bases = [&](int layer) {
        return repeated(width, [&](int i) { return (i == 0 ? " : " : ", ") + name(layer, i); });
    };
    std::string out = "int v;\n";
    for (int layer = 0; layer < layers; ++layer) {
        out += repeated(width, [&](int i) {
            return "struct " + name(layer, i) + (layer == 0 ? "" : bases(layer - 1)) + " {};\n";
        });
    }
    return out + "struct Top" + bases(layers - 1) + " { int f() { return v; } };\n";
}

// A class every route reaches is asked once, not once a route.
TEST(CppSteps, BasesReachedByManyRoutes) {
    const auto cost = [](int width) {
        const auto text = lattice(width);
        return static_cast<double>(steps_to_resolve(text)) / static_cast<double>(text.size());
    };
    const auto narrow = cost(3);
    EXPECT_GT(narrow, 0);
    EXPECT_LE(cost(12), 3 * narrow) << "steps a byte, of bases four times as wide";
}

// The base of a class in a class is looked up through the bases of the one around it, and so
// is each of those: once a base, however many ask. Twice as deep, twice as many scopes to
// search from twice as many classes.
TEST(CppSteps, BasesOfNestedClasses) {
    const auto cost = [](int deep) {
        const auto text =
            "struct R { int v; };\n" +
            repeated(deep, [](int i) { return "struct N" + std::to_string(i) + " : R {\n"; }) +
            "int f() { return v; }\n" + repeated(deep, [](int) { return "};\n"; });
        return static_cast<double>(steps_to_resolve(text));
    };
    const auto shallow = cost(5);
    EXPECT_GT(shallow, 0);
    EXPECT_LE(cost(10), 5 * shallow);
}

// `using namespace` in a namespace that is itself named by one: each is searched once.
TEST(CppSteps, NamespacesThatNominateTheNext) {
    for (const std::string use : {"n0::hit();", "using namespace n0; hit();", "n0::in::hit();"}) {
        const auto cost = [&](int n) {
            const auto space = [](int i) { return "namespace n" + std::to_string(i); };
            return steps_to_resolve(repeated(n + 1, [&](int i) { return space(i) + " {}\n"; }) +
                                    repeated(n,
                                             [&](int i) {
                                                 return space(i) + " { using namespace ::n" +
                                                        std::to_string(i + 1) + "; }\n";
                                             }) +
                                    space(n) +
                                    " { void hit(); namespace in { void hit(); } }\nvoid f() { " +
                                    use + " }\n");
        };
        EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear) << use;
    }
}

// `using A2 = P<A1, A1>;` names the one before twice: 2^N types, of which N are different.
TEST(CppSteps, AliasesThatNameTheOneBeforeTwice) {
    const auto cost = [](int n) {
        return steps_to_resolve(
            "namespace N {\nstruct A0 {};\nvoid g(A0);\n}\nvoid g(int);\nusing N::A0;\n"
            "template <class A, class B> struct P {};\n" +
            repeated(n,
                     [](int i) {
                         const auto before = "A" + std::to_string(i);
                         return "using A" + std::to_string(i + 1) + " = P<" + before + ", " +
                                before + ">;\n";
                     }) +
            "void run(A" + std::to_string(n) + " a) { g(a); }\n");
    };
    EXPECT_LE(ulsp::test::growth(cost, 2), ulsp::test::linear); // 16 is as far as one is followed
}

} // namespace
