// `K::Fire` with `using K = Kind;`: a path through an alias.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::Targets;
using test::targets;
using test::targets_in;

bool holds(const Targets& all, const std::string& one) {
    return std::ranges::find(all, one) != all.end();
}

const std::string kSim = "namespace sim {\nenum class Kind {\n  flood,\n  fire };\nstruct Row {\n"
                         "  static const int kMax = 3;\n  static int make();\n  struct Cell {\n"
                         "    static int size(); };\n};\n}\n";

TEST(CppAliases, WhatIsInAnAliasIsInTheTypeItStandsFor) {
    const std::string econ = kSim + "namespace econ {\nusing Kind = sim::Kind;\n"
                                    "using Other = sim::Row;\nusing Again = Other;\n";
    EXPECT_TRUE(
        holds(targets_in(econ + "Kind run() { return Kind::fire; }\n}\n", "main.cpp:econ::run"),
              "main.cpp:4"));
    EXPECT_TRUE(
        holds(targets_in(econ + "int run() { return Other::kMax; }\n}\n", "main.cpp:econ::run"),
              "main.cpp:6"));
    EXPECT_TRUE(
        holds(targets_in(econ + "int run() { return Again::make(); }\n}\n", "main.cpp:econ::run"),
              "main.cpp:7"));
    EXPECT_TRUE(holds(
        targets_in(econ + "int run() { return Again::Cell::size(); }\n}\n", "main.cpp:econ::run"),
        "main.cpp:9"));
    EXPECT_TRUE(
        holds(targets_in(econ + "}\nint run() { return econ::Again::make(); }\n"), "main.cpp:7"));
}

TEST(CppAliases, AnAliasInAFunctionIsFollowed) {
    EXPECT_EQ(targets_in(kSim + "int run() {\n  using K = sim::Row;\n  return K::make();\n}\n"),
              (Targets{"main.cpp:13", "main.cpp:7"}));
    // Each function's own.
    const std::string two = kSim + "struct Row {\n  static int make(); };\nint other() {\n"
                                   "  using K = Row;\n  return K::make(); }\nint run() {\n"
                                   "  using K = sim::Row;\n  return K::make(); }\n";
    EXPECT_TRUE(holds(targets_in(two), "main.cpp:7"));
    EXPECT_FALSE(holds(targets_in(two), "main.cpp:13"));
    EXPECT_TRUE(holds(targets_in(two, "main.cpp:other"), "main.cpp:13"));
}

TEST(CppAliases, AnAliasIsLookedUpWhereItIsWritten) {
    // At the alias `Row` is sim's; where it is used, another is nearer.
    EXPECT_TRUE(holds(targets(Files{{"a.hpp", "#pragma once\n" + kSim +
                                                  "namespace econ {\n"
                                                  "using namespace sim;\nusing Other = Row;\n}\n"},
                                    {"main.cpp", "#include \"a.hpp\"\nnamespace app {\n"
                                                 "struct Row {\n  static int make(); };\n"
                                                 "int run() { return econ::Other::make(); }\n}\n"}},
                              "main.cpp:app::run"),
                      "a.hpp:8"));
}

/// The alias of a block that has ended, and what is hidden behind a template's parameter.
TEST(CppAliases, AnAliasOutOfSightIsNotFollowed) {
    const auto ended = targets_in(kSim + "struct K {\n  static int make(); };\nint run() {\n"
                                         "  {\n    using K = sim::Row; }\n  return K::make(); }\n");
    EXPECT_FALSE(holds(ended, "main.cpp:7")) << testing::PrintToString(ended);
    EXPECT_TRUE(holds(ended, "main.cpp:13")) << testing::PrintToString(ended);
    const auto dependent = targets_in("struct T {\n  static int make(); };\n"
                                      "template <class T> struct Box {\n  using X = T;\n"
                                      "  int run() { return X::make(); }\n};\n",
                                      "main.cpp:Box::run");
    EXPECT_FALSE(holds(dependent, "main.cpp:2")) << testing::PrintToString(dependent);
}

/// Which of the cases of a template it is, its arguments say.
TEST(CppAliases, AnAliasOfASpecializedTemplateIsAGuess) {
    const auto found = targets_in("template <class T> struct Box {\n  static int make(); };\n"
                                  "template <> struct Box<int> {\n  static int make(); };\n"
                                  "using Ints = Box<int>;\nint run() { return Ints::make(); }\n");
    EXPECT_FALSE(holds(found, "main.cpp:2")) << testing::PrintToString(found);
}

TEST(CppAliases, AnAliasUnderAConditionIsAGuess) {
    const auto found = targets_in(kSim + "struct Row {\n  static int make(); };\n#if A\n"
                                         "using K = Row;\n#else\nusing K = sim::Row;\n#endif\n"
                                         "int run() { return K::make(); }\n");
    EXPECT_FALSE(holds(found, "main.cpp:7")) << testing::PrintToString(found);
    EXPECT_FALSE(holds(found, "main.cpp:13")) << testing::PrintToString(found);
}

} // namespace
