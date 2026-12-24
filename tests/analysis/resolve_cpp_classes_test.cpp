// A C++ class declared in one place and written out in another: who names either uses the
// one class (ADR 0020).
#include "cpp_targets.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::Targets;
using test::targets;
using test::targets_in;

const std::string kStore = "#pragma once\nclass Store {\npublic:\n  int size();\n};\n";
const std::string kForward = "#pragma once\nclass Store;\n";

TEST(CppClasses, AClassDeclaredHereIsTheOneWrittenOutElsewhere) {
    const Files files{{"store.hpp", kStore},
                      {"forward.hpp", kForward},
                      {"main.cpp", "#include \"forward.hpp\"\nvoid run(Store* s);\n"}};
    EXPECT_EQ(targets(files), Targets{"store.hpp:2"});
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto edges = g.dump_edges();
    EXPECT_NE(std::ranges::find(edges, "store.hpp:Store -defines[resolved]-> forward.hpp:Store"),
              edges.end())
        << testing::PrintToString(edges);
}

TEST(CppClasses, DeclaredTwiceItIsStillOneClass) {
    EXPECT_EQ(targets_in("class Store;\nclass Store;\nvoid run(Store* s);\nclass Store {\n};\n"),
              Targets{"main.cpp:4"});
}

/// Two programs in one workspace, each with a `Store` of its own: which one the header
/// means, it does not say, and neither may be told that nobody uses it.
TEST(CppClasses, OfTwoClassesWrittenOutEitherMayBeMeant) {
    const auto found = targets(Files{{"a/store.hpp", kStore},
                                     {"b/store.hpp", kStore},
                                     {"forward.hpp", kForward},
                                     {"main.cpp", "#include \"forward.hpp\"\n"
                                                  "void run(Store* s);\n"}});
    EXPECT_EQ(found, (Targets{"? a/store.hpp:2", "? b/store.hpp:2", "? forward.hpp:2"}));
}

TEST(CppClasses, AClassWrittenOutForTwoPlatformsMayBeEither) {
    const auto found = targets(
        Files{{"store.hpp", "#pragma once\n#if WIN\nclass Store {\n};\n#else\nclass Store {\n"
                            "};\n#endif\n"},
              {"main.cpp", "class Store;\nvoid run(Store* s);\n"}});
    EXPECT_EQ(found, (Targets{"? main.cpp:1", "? store.hpp:3", "? store.hpp:6"}));
}

/// What a file shows written out is meant, whatever another program calls so.
TEST(CppClasses, AClassInViewIsMeantBesideAnotherProgramsOwn) {
    EXPECT_EQ(targets(Files{{"a/store.hpp", kStore},
                            {"b/store.hpp", kStore},
                            {"a/main.cpp", "#include \"store.hpp\"\nclass Store;\n"
                                           "void run(Store* s);\n"}},
                      "a/main.cpp:run"),
              Targets{"a/store.hpp:2"});
}

TEST(CppClasses, AClassOfAnotherNamespaceIsAnother) {
    EXPECT_EQ(targets(Files{{"store.hpp", "namespace app {\nclass Store {\n};\n}\n"},
                            {"main.cpp", "class Store;\nvoid run(Store* s);\n"}}),
              Targets{"main.cpp:1"});
}

/// The definition goes, and what named it is resolved again.
TEST(CppClasses, WithoutItsDefinitionTheDeclarationIsWhatIsNamed) {
    Files files{{"store.hpp", kStore},
                {"forward.hpp", kForward},
                {"main.cpp", "#include \"forward.hpp\"\nvoid run(Store* s);\n"}};
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    EXPECT_EQ(targets(g), Targets{"store.hpp:2"});
    test::load(g, {{"store.hpp", "#pragma once\n"}});
    EXPECT_EQ(targets(g), Targets{"forward.hpp:2"});
    test::load(g, {{"store.hpp", kStore}});
    EXPECT_EQ(targets(g), Targets{"store.hpp:2"});
}

// --- `struct Job::State {`

const std::string kJob = "namespace app {\nclass Job {\n  struct State;\n  enum class Mode;\n"
                         "  State* s;\n  int go();\n};\nstruct Job::State {\n  int req;\n"
                         "  int run();\n  int own() { return req; }\n};\n"
                         "enum class Job::Mode {\n  slow };\n"
                         "int Job::State::run() { return req; }\n"
                         "int Job::go() { return s->run(); }\n}\n";

TEST(CppClasses, OneWrittenOutsideItsClassIsNamedByIt) {
    const auto f = test::extract("cpp", kJob);
    std::vector<std::string> names;
    for (const auto name : f.defs.qualified_name) {
        names.emplace_back(f.str(name));
    }
    EXPECT_EQ(names, (std::vector<std::string>{"app", "app::Job", "app::Job::s", "app::Job::go",
                                               "app::Job::State", "app::Job::State::req",
                                               "app::Job::State::run", "app::Job::State::own",
                                               "app::Job::Mode", "app::Job::Mode::slow",
                                               "app::Job::State::run", "app::Job::go"}));
}

TEST(CppClasses, WhatIsWrittenOutsideItsClassIsFound) {
    EXPECT_EQ(targets_in(kJob, "main.cpp:app::Job::State::own"), Targets{"main.cpp:9"});
    EXPECT_EQ(targets_in(kJob, "main.cpp:app::Job::State::run"),
              (Targets{"main.cpp:2", "main.cpp:8", "main.cpp:9"}));
    EXPECT_EQ(targets_in(kJob, "main.cpp:app::Job::go"),
              (Targets{"main.cpp:15", "main.cpp:2", "main.cpp:5"}));
}

/// Two classes with a `State` each: a member is its own `State`'s, never the other's.
TEST(CppClasses, OneWrittenOutsideItsClassIsNotTheOthers) {
    const std::string two = "struct A {\n  struct State;\n};\nstruct B {\n  struct State;\n};\n"
                            "struct A::State {\n  int req;\n  int own() { return req; }\n};\n"
                            "struct B::State {\n  int req;\n  int own() { return req; }\n};\n";
    EXPECT_EQ(targets_in(two, "main.cpp:A::State::own"), Targets{"main.cpp:8"});
    EXPECT_EQ(targets_in(two, "main.cpp:B::State::own"), Targets{"main.cpp:12"});
}

/// `struct Job::State* s` names the class, and has no body: it is no definition.
TEST(CppClasses, NamingANestedClassDefinesNothing) {
    const auto f = test::extract("cpp", "struct Job {\n  struct State;\n};\n"
                                        "void go(struct Job::State* s);\n"
                                        "struct Job::State* one;\n");
    for (const auto name : f.defs.qualified_name) {
        EXPECT_NE(f.str(name), "Job::State");
    }
}

} // namespace
