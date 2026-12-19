// One function, declared in a header and defined once out of line, is one
// entity: a call of it is certain, and its definition `defines` the declaration.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <algorithm>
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

TEST(ResolveIncludes, ClearingEnvironmentMustBeAnUnmodifiedEnvCommand) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(
        g,
        {{"main.cpp", "#include <api.hpp>\n"},
         {"include/api.hpp", "struct Api {};\n"},
         {"compile_commands.json",
          R"([{"directory":"/ws","file":"main.cpp","arguments":["env","-i","CPLUS_INCLUDE_PATH=/elsewhere","c++","-Iinclude","main.cpp"]}])"}});
    const auto found = g.dump_edges();
    EXPECT_EQ(std::ranges::find(found, "main.cpp -imports[resolved]-> include/api.hpp"),
              found.end());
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

TEST(CppEntity, ACDefinitionWithEmptyParenthesesTakesNothing) {
    const auto c = [](const std::string& declared, const std::string& defined) {
        return defines({{"f.h", declared + "\n"}, {"f.c", "#include \"f.h\"\n" + defined + "\n"}});
    };
    EXPECT_TRUE(c("void f(void);", "void f() {}"));
    EXPECT_TRUE(c("void f(void);", "void f(void) {}"));
    // A prototype without a list promises nothing about the parameters.
    EXPECT_FALSE(c("void f();", "void f(int n) {}"));
}

TEST(CppEntity, ATemplateIsItsHeadToo) {
    const auto joined = [](const std::string& declared, const std::string& defined) {
        return defines(
            project(declared + " void f(int);", defined + " void f(int n) {}", "int x;"));
    };
    EXPECT_TRUE(joined("template <int N>", "template <int M>"));
    EXPECT_TRUE(joined("template <class T = int, int N = 1>", "template <typename U, int N>"));
    EXPECT_FALSE(joined("template <int N>", "template <bool B>"));
    EXPECT_FALSE(joined("template <class T>", "template <class... T>"));
    EXPECT_FALSE(joined("template <class T>", "template <class T, class U>"));
    EXPECT_FALSE(joined("template <class T> requires A<T>", "template <class T> requires B<T>"));
    EXPECT_FALSE(joined("", "template <class T>"));
}

TEST(CppEntity, ATemplateIsItsResultToo) {
    const auto joined = [](const std::string& declared, const std::string& defined) {
        return defines(project("template <class T> " + declared + ";",
                               "template <class T> " + defined + " { return {}; }", "int x;"));
    };
    EXPECT_TRUE(joined("typename T::a f(T)", "typename T::a f(T v)"));
    EXPECT_TRUE(joined("T & f(T)", "T& f(T v)"));
    EXPECT_FALSE(joined("typename T::a f(T)", "typename T::b f(T v)"));
    EXPECT_FALSE(joined("auto f(T) -> typename T::a", "auto f(T v) -> typename T::b"));
    EXPECT_FALSE(joined("T f(T)", "T* f(T v)"));
    EXPECT_FALSE(joined("const T* f(T)", "T* f(T v)"));
    EXPECT_FALSE(joined("T* const* f(T)", "T** f(T v)"));
    EXPECT_FALSE(joined("int (*f(T))(char)", "int (*f(T v))(long)"));
    EXPECT_TRUE(joined("int (*f(T))(char)", "int (*f(T v))(char)"));
}

TEST(CppEntity, ATrailingConstraintIsComparedByItsTokens) {
    const auto joined = [](const std::string& declared, const std::string& defined) {
        return defines(project("template <class T> void f(T) requires " + declared + ";",
                               "template <class T> void f(T v) requires " + defined + " {}",
                               "int x;"));
    };
    EXPECT_TRUE(joined("C<T>", "C< T >"));
    EXPECT_FALSE(joined("C<T>", "D<T>"));
}

/// Without a definition no edge joins the two: dropping one would hide its callers.
TEST(CppEntity, TwoPrototypesWithoutADefinitionStayCandidates) {
    EXPECT_EQ(targets({{"a.hpp", "#pragma once\nnamespace n { void f(int); }\n"},
                       {"b.hpp", "#pragma once\nnamespace n { void f(int); }\n"},
                       {"main.cpp", "#include \"a.hpp\"\n#include \"b.hpp\"\n"
                                    "void run() { n::f(1); }\n"}}),
              (Targets{"? a.hpp:2", "? b.hpp:2"}));
}

TEST(CppEntity, ManyOverloadsEachFindTheirOwn) {
    std::string declared;
    std::string defined;
    for (int i = 0; i < 40; ++i) {
        const auto type = "T" + std::to_string(i);
        declared += "struct " + type + " {};\nvoid f(" + type + ");\n";
        defined += "void f(" + type + " v) {}\n";
    }
    const auto all = edges(project(declared, defined, "int x;"));
    std::size_t joined = 0;
    for (auto at = all.find("-defines["); at != std::string::npos;
         at = all.find("-defines[", at + 1)) {
        ++joined;
    }
    EXPECT_EQ(joined, 40U);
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
    auto two = files;
    two["other.cpp"] = "namespace n { void f(int b) {} }\n";
    EXPECT_EQ(test::reference_edges(g), edges(two)) << "what a fresh index has";
    EXPECT_EQ(edges(two).find("-defines["), std::string::npos);
    g.remove("other.cpp");
    g.settle();
    EXPECT_EQ(test::reference_edges(g), before);
}

/// A nested include directory must be configured, not inferred from its name.
TEST(CppEntity, ABareQuotedIncludeFindsTheOneIncludeDirectory) {
    Files files{{"lib/include/api.h", "#pragma once\nvoid f(int);\n"},
                {"lib/src/api.cpp", "#include \"api.h\"\nvoid f(int n) {}\n"},
                {"main.cpp", "#include \"api.h\"\nvoid run() { f(1); }\n"}};
    EXPECT_EQ(targets(files), Targets{"? lib/include/api.h:2"});
    files["compile_commands.json"] =
        R"([{"directory":"/ws","file":"main.cpp","command":"env -i c++ -Ilib/include main.cpp"},{"directory":"/ws","file":"lib/src/api.cpp","command":"env -i c++ -Ilib/include lib/src/api.cpp"}])";
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(g, files);
    EXPECT_EQ(targets(g), Targets{"lib/include/api.h:2"});
    files.erase("compile_commands.json");
    files["old/include/api.h"] = "void f(int);\n";
    const auto two = edges(files);
    EXPECT_EQ(two.find("main.cpp: -imports["), std::string::npos) << two;
    const auto found = targets(files);
    EXPECT_FALSE(found.empty());
    for (const auto& t : found) {
        EXPECT_TRUE(t.starts_with("? ")) << t;
    }
}

/// The system may have an angled header or a library vendored here, and has
/// `byteswap.h`: a copy in some include directory proves nothing.
TEST(CppEntity, ABareAngledIncludeIsNotLookedForAcrossTheWorkspace) {
    const auto target = [](const std::string& include) {
        return targets({{"lib/include/own.h", "#pragma once\nint swap(int);\n"},
                        {"vendor/include/zlib.h", "#pragma once\nint swap(int);\n"},
                        {"vendor/include/openssl/ssl.h", "#pragma once\nint swap(int);\n"},
                        {"vendor/include/byteswap.h", "#pragma once\nint swap(int);\n"},
                        {"main.cpp", "#include " + include + "\nvoid run() { swap(1); }\n"}});
    };
    for (const char* include : {"\"own.h\"", "<own.h>", "\"zlib.h\"", "<openssl/ssl.h>",
                                "<byteswap.h>", "\"byteswap.h\""}) {
        for (const auto& t : target(include)) {
            EXPECT_TRUE(t.starts_with("? ")) << include << ' ' << t;
        }
    }
}

} // namespace

TEST(CppVisits, QualifiedTemplateArgumentWithTriviaAssociatesNamespace) {
    for (const std::string separator : {" :: ", " /*a*/ :: /*b*/ ", " //a\n :: "}) {
        SCOPED_TRACE(separator);
        const std::string source = "template<class> struct Box {};\n"
                                   "namespace app { struct X {};\nvoid f(Box<X>); }\n"
                                   "void f(...);\nvoid run(Box<app" +
                                   separator + "X> x) { f(x); }\n";
        const auto actual = ulsp::analysis::test::targets_in(source);
        EXPECT_EQ(std::ranges::count(actual, "main.cpp:3") +
                      std::ranges::count(actual, "? main.cpp:3"),
                  1);
    }
}
