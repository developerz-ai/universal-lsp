// Namespaces a macro opens (`LIB_BEGIN` for `namespace lib {`): what a path into one means,
// and what it does not.
#include "cpp_targets.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::Targets;
using test::targets;

const std::string kBase =
    "#pragma once\n"
    "#ifndef LIB_BEGIN\n"
    "#  define LIB_BEGIN \\\n    namespace lib {   \\\n    inline namespace v1 {\n"
    "#  define LIB_END \\\n    }               \\\n    }\n"
    "#endif\n";

/// `body` between the macros, in a header of its own.
Files with(const std::string& body, const std::string& main) {
    return {
        {"base.hpp", kBase},
        {"lib.hpp", "#pragma once\n#include \"base.hpp\"\nLIB_BEGIN\n\n" + body + "\nLIB_END\n"},
        {"main.cpp", "#include \"lib.hpp\"\n" + main}};
}

TEST(CppOpened, APathLeadsIntoIt) {
    EXPECT_EQ(targets(with("void print(int n);", "void run() { lib::print(1); }\n")),
              Targets{"lib.hpp:5"});
    EXPECT_EQ(targets(with("void print(int n);", "void run() { lib::v1::print(1); }\n")),
              Targets{"lib.hpp:5"});
    EXPECT_EQ(targets(with("void print(int n);", "void run() { ::lib::print(1); }\n")),
              Targets{"lib.hpp:5"});
    EXPECT_EQ(targets(with("struct view {\n  int size();\n};",
                           "int run(lib::view v) { return v.size(); }\n")),
              (Targets{"lib.hpp:5", "lib.hpp:6"}));
    EXPECT_EQ(targets(with("namespace detail {\nvoid copy();\n}",
                           "void run() { lib::detail::copy(); }\n")),
              Targets{"lib.hpp:6"});
}

TEST(CppOpened, AnAliasAndAUsingStatementReadThePath) {
    EXPECT_EQ(
        targets(with("void print(int n);", "namespace l = lib;\nvoid run() { l::print(1); }\n")),
        Targets{"lib.hpp:5"});
    EXPECT_EQ(targets(with("void print(int n);", "using lib::print;\nvoid run() { print(1); }\n")),
              Targets{"lib.hpp:5"});
    EXPECT_EQ(
        targets(with("void print(int n);", "using namespace lib;\nvoid run() { print(1); }\n")),
        Targets{"lib.hpp:5"});
}

/// A program specializes the library's templates in a `namespace lib` it writes out.
TEST(CppOpened, WrittenOutElsewhereItIsTheSameNamespace) {
    EXPECT_EQ(targets(with("void print(int n);", "namespace lib {\nvoid extra();\n}\n"
                                                 "void run() { lib::print(1); lib::extra(); }\n")),
              (Targets{"lib.hpp:5", "main.cpp:3"}));
}

// --- What a path into it does not mean

TEST(CppOpened, WhatStandsOutsideTheMacrosIsNotInIt) {
    // Before the first, behind the last, and in the program that uses it.
    for (const std::string lib : {"void print(int n);\nLIB_BEGIN\n\nvoid other();\nLIB_END\n",
                                  "LIB_BEGIN\n\nvoid other();\nLIB_END\n\nvoid print(int n);\n",
                                  "LIB_BEGIN\n\nvoid other();\nLIB_END\n"}) {
        const auto found = targets(
            Files{{"base.hpp", kBase},
                  {"lib.hpp", "#pragma once\n#include \"base.hpp\"\n" + lib},
                  {"main.cpp",
                   "#include \"lib.hpp\"\nvoid print(int n);\nvoid run() { lib::print(1); }\n"}});
        for (const auto& one : found) {
            EXPECT_TRUE(one.starts_with("? ")) << lib << one;
        }
    }
}

TEST(CppOpened, OneOfThatNameOutsideIsNoSecond) {
    EXPECT_EQ(
        targets(with("void print(int n);", "void print(int n);\nvoid run() { lib::print(1); }\n")),
        Targets{"lib.hpp:5"});
}

TEST(CppOpened, AnotherLibrarysMacroOpensAnother) {
    const std::string other = "#define OUR_BEGIN namespace ours {\n#define OUR_END }\n";
    EXPECT_EQ(
        targets(Files{{"base.hpp", kBase + other},
                      {"lib.hpp", "#pragma once\n#include \"base.hpp\"\n"
                                  "LIB_BEGIN\n\nvoid print(int n);\nLIB_END\n"
                                  "OUR_BEGIN\n\nvoid print(int n);\nOUR_END\n"},
                      {"main.cpp", "#include \"lib.hpp\"\nvoid run() { ours::print(1); }\n"}}),
        Targets{"lib.hpp:9"});
}

TEST(CppOpened, ANamespaceInsideIsFoundAgainBehindItsEnd) {
    const std::string inner = "#define DETAIL_BEGIN namespace detail {\n#define DETAIL_END }\n";
    EXPECT_EQ(targets(Files{{"base.hpp", kBase + inner},
                            {"lib.hpp", "#pragma once\n#include \"base.hpp\"\n"
                                        "LIB_BEGIN\n\nDETAIL_BEGIN\nvoid copy();\nDETAIL_END\n"
                                        "void print(int n);\nLIB_END\n"},
                            {"main.cpp", "#include \"lib.hpp\"\nvoid run() { lib::print(1); }\n"}}),
              Targets{"lib.hpp:8"});
}

TEST(CppOpened, WithoutTheHeaderNothingIsCertain) {
    auto files = with("void print(int n);", "void run() { lib::print(1); }\n");
    files["main.cpp"] = "void run() { lib::print(1); }\n";
    for (const auto& one : targets(files)) {
        EXPECT_TRUE(one.starts_with("? ")) << one;
    }
}

/// The macro comes to open another namespace: whoever includes it is resolved again.
TEST(CppOpened, AnEditOfTheMacroIsSeen) {
    auto files = with("void print(int n);", "void run() { lib::print(1); }\n");
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    EXPECT_EQ(targets(g), Targets{"lib.hpp:5"});
    test::load(g, {{"base.hpp", "#pragma once\n#define LIB_BEGIN namespace ours {\n"
                                "#define LIB_END }\n"}});
    for (const auto& one : targets(g)) {
        EXPECT_TRUE(one.starts_with("? ")) << one;
    }
    test::load(g, {{"base.hpp", kBase}});
    EXPECT_EQ(targets(g), Targets{"lib.hpp:5"});
}

// --- What is told of a macro

std::vector<std::string> aliases(const std::string& source) {
    const auto f = test::extract("cpp", source);
    std::vector<std::string> out;
    for (std::size_t i = 0; i < f.namespace_aliases.size(); ++i) {
        out.push_back(std::string(f.str(f.namespace_aliases.name[i])) + "=" +
                      std::string(f.str(f.namespace_aliases.target[i])));
    }
    return out;
}

TEST(CppOpened, TheMacroSaysWhatItOpens) {
    using Told = std::vector<std::string>;
    EXPECT_EQ(aliases("#define A namespace a { inline namespace v1 {\n"),
              (Told{"{A=", "a=#A", "v1=#A"}));
    EXPECT_EQ(aliases("#define A namespace a::b {\n"), (Told{"{A=", "a=#A", "b=#A"}));
    EXPECT_EQ(aliases("#define A namespace a API_EXPORT {\n"), Told{});
    EXPECT_EQ(aliases("#define A namespace a { inline namespace JOIN(v, 1) {\n"),
              (Told{"{A=", "a=#A"}));
    EXPECT_EQ(aliases("#define E } }\n"), Told{"}E="});
    // Closed again, inline alone, a definition, the library's own, one with arguments.
    EXPECT_EQ(aliases("#define A namespace a { int x; }\n#define B inline namespace v1 {\n"
                      "#define C namespace c = a;\n#define D namespace std {\n"
                      "#define F(x) namespace x {\n#define G if (x) {\n"),
              Told{});
    // On a line of its own, outside everything.
    EXPECT_EQ(aliases("LIB_BEGIN\n\nstruct API_X S { };\n\nLIB_END\n"),
              (Told{"#LIB_BEGIN=", "#LIB_END="}));
}

} // namespace
