// A C++ class declared in one place and written out in another: who names either uses the
// one class (ADR 0020).
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <string>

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
    EXPECT_NE(g.dump_edges().find("store.hpp:Store -defines[resolved]-> forward.hpp:Store"),
              std::string::npos)
        << g.dump_edges();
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

} // namespace
