// One function, declared in a header and defined once out of line, is one
// entity: a call of it is certain, and its definition `defines` the declaration.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::targets;
using test::Targets;

/// `declared` in f.hpp, `defined` in f.cpp, and main.cpp's `run` doing `body`.
Files project(const std::string& declared, const std::string& defined, const std::string& body) {
    return {{"f.hpp", "#pragma once\n" + declared + "\n"},
            {"f.cpp", "#include \"f.hpp\"\n" + defined + "\n"},
            {"main.cpp", "#include \"f.hpp\"\nvoid run() { " + body + " }\n"}};
}

std::string edges(const Files& files) {
    graph::CodeGraph g;
    test::load(g, files);
    return test::reference_edges(g);
}

bool defines(const Files& files) {
    return edges(files).find("-defines[") != std::string::npos;
}

TEST(CppEntity, ACallOfADeclaredFunctionDefinedOnceIsCertain) {
    const auto files = project("namespace n { int f(int, int = 1); }",
                               "namespace n { int f(int a, int b) { return a; } }", "n::f(1);");
    EXPECT_EQ(targets(files), Targets{"f.hpp:2"});
    EXPECT_NE(edges(files).find("f.cpp:n::f -defines[resolved]-> f.hpp:n::f\n"), std::string::npos)
        << edges(files);
}

TEST(CppEntity, AnExportMacroAndExternCChangeNothing) {
    const auto files =
        project("#define API __attribute__((visibility(\"default\")))\n"
                "#ifdef __cplusplus\nextern \"C\" {\n#endif\n"
                "API\nint f(const char* text, unsigned long* out);\n"
                "#ifdef __cplusplus\n}\n#endif",
                "int f(const char* s, unsigned long* result) { return 0; }", "f(\"\", 0);");
    EXPECT_EQ(targets(files), Targets{"f.hpp:7"});
    EXPECT_TRUE(defines(files)) << edges(files);
}

TEST(CppEntity, AMemberDefinedOutOfLineIsItsDeclaration) {
    EXPECT_NE(edges(project("struct S { void go(int); };", "void S::go(int n) {}", "S s;"))
                  .find("f.cpp:S::go -defines[resolved]-> f.hpp:S::go\n"),
              std::string::npos);
}

TEST(CppEntity, OverloadsStaySeparate) {
    EXPECT_FALSE(defines(project("void f(int);", "void f(long n) {}", "f(1);")));
    EXPECT_FALSE(defines(
        project("namespace a { void f(int); }", "namespace b { void f(int n) {} }", "a::f(1);")));
    EXPECT_FALSE(defines(
        project("struct A { void f(); };\nstruct B { void f(); };", "void C::f() {}", "A a;")));
    // `const` after the parameters is part of which member it is.
    EXPECT_FALSE(
        defines(project("struct S { int at() const; };", "int S::at() { return 1; }", "S s;")));
}

TEST(CppEntity, InternalLinkageIsAnotherFunction) {
    EXPECT_FALSE(defines(project("void f(int);", "static void f(int n) {}", "f(1);")));
    EXPECT_FALSE(defines(project("void f(int);", "namespace { void f(int n) {} }", "f(1);")));
}

TEST(CppEntity, ACFunctionIsOneToo) {
    const auto c = [](const std::string& declared, const std::string& defined) {
        return edges({{"f.h", "#ifndef F_H\n#define F_H\nint *f(const char *s, int n);\n" +
                                  declared + "\n#endif\n"},
                      {"f.c", "#include \"f.h\"\n" + defined + "\n"},
                      {"main.c", "#include \"f.h\"\nvoid run(void) { f(\"\", 1); }\n"}});
    };
    const auto one = c("", "int *f(const char *text, int count) { return 0; }");
    EXPECT_NE(one.find("f.c:f -defines[resolved]-> f.h:f\n"), std::string::npos) << one;
    EXPECT_NE(one.find("main.c:run -calls[resolved]-> f.h:f\n"), std::string::npos) << one;
    EXPECT_EQ(c("", "static int *f(const char *text, int count) { return 0; }").find("-defines["),
              std::string::npos);
}

TEST(CppEntity, ACCallSeesWhatAnIncludedHeaderIncludes) {
    const Files files{{"all.h", "#ifndef A_H\n#define A_H\n#include \"f.h\"\n#endif\n"},
                      {"f.h", "#ifndef F_H\n#define F_H\nint f(int n);\n#endif\n"},
                      {"f.cpp", "#include \"f.h\"\nint f(int n) { return n; }\n"},
                      {"main.c", "#include \"all.h\"\nvoid run(void) { f(1); }\n"}};
    EXPECT_EQ(targets(files, "main.c:run"), Targets{"f.h:3"});
}

TEST(CppEntity, TwoDefinitionsProveNothing) {
    auto files =
        project("namespace n { void f(int); }", "namespace n { void f(int a) {} }", "n::f(1);");
    files["other.cpp"] = "#include \"f.hpp\"\nnamespace n { void f(int b) {} }\n";
    EXPECT_FALSE(defines(files));
    EXPECT_EQ(targets(files), (Targets{"? f.cpp:2", "? f.hpp:2", "? other.cpp:2"}));
}

TEST(CppEntity, ASecondDefinitionArrivingAndLeavingIsFollowed) {
    const auto files =
        project("namespace n { void f(int); }", "namespace n { void f(int a) {} }", "n::f(1);");
    graph::CodeGraph g;
    test::load(g, files);
    const auto before = test::reference_edges(g);
    EXPECT_NE(before.find("-defines["), std::string::npos);
    test::feed(g, "other.cpp", "namespace n { void f(int b); }\n");
    g.settle();
    test::feed(g, "other.cpp", "namespace n { void f(int b) {} }\n"); // only a body was added
    g.settle();
    EXPECT_EQ(test::reference_edges(g).find("-defines["), std::string::npos);
    g.remove("other.cpp");
    g.settle();
    EXPECT_EQ(test::reference_edges(g), before);
}

/// `graph-lite.h` in a nested project's include directory, named bare.
TEST(CppEntity, ABareQuotedIncludeFindsTheOneIncludeDirectory) {
    Files files{{"lib/include/api.h", "#pragma once\nvoid f(int);\n"},
                {"lib/src/api.cpp", "#include \"api.h\"\nvoid f(int n) {}\n"},
                {"main.cpp", "#include \"api.h\"\nvoid run() { f(1); }\n"}};
    EXPECT_EQ(targets(files), Targets{"lib/include/api.h:2"});
    files["old/include/api.h"] = "void f(int);\n";
    for (const auto& t : targets(files)) {
        EXPECT_TRUE(t.starts_with("? ")) << t;
    }
}

} // namespace
