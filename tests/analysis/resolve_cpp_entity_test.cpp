// One function, declared in a header and defined once out of line, is one
// entity: a call of it is certain, and its definition `defines` the declaration.
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <set>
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
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    // By a path of any length: without the edge a rename of `go` leaves its body behind.
    for (const auto& [path, declared] :
         Files{{"n::S::go", "namespace n { struct S { void go(int); }; }"},
               {"n::O::S::go", "namespace n { struct O { struct S { void go(int); }; }; }"}}) {
        const auto found = edges(project(declared, "void " + path + "(int n) {}", ""));
        EXPECT_NE(found.find("f.cpp:" + path + " -defines[resolved]-> f.hpp:" + path + "\n"),
                  std::string::npos)
            << found;
    }
}

// `to_json`, `operator<<`: a name may have more overloads than 16 bits of a hash tell apart. Of
// these about ten pairs shared theirs, and the header's one led to the other's body.
TEST(CppEntity, ManyOverloadsAreEachTheirOwn) {
    constexpr std::size_t overloads = 1200;
    std::string text;
    for (std::size_t i = 0; i < overloads; ++i) {
        text += "void to(Row" + std::to_string(i) + ");\n";
    }
    const auto facts = test::extract("cpp", text);
    const auto& arity = *facts.arity;
    ASSERT_EQ(arity.function.size(), overloads);
    std::set<std::uint32_t> names;
    for (std::size_t row = 0; row < overloads; ++row) {
        EXPECT_NE(arity.types(row), extract::kUnknownParameters);
        names.insert(extract::cpp_bare(arity.types(row)));
    }
    EXPECT_EQ(names.size(), overloads);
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

/// `static` is said of one overload, in all of its declarations.
TEST(CppEntity, InternalLinkageIsOfOneOverload) {
    const auto overload = edges(
        project("void f(double);", "static void f(int n) {}\nvoid f(double n) {}", "f(1.0);"));
    EXPECT_NE(overload.find("f.cpp:f -defines[resolved]-> f.hpp:f\n"), std::string::npos)
        << overload;
    const auto again = edges({{"a.cpp", "static void f(int);\nvoid f(int n) {}\n"},
                              {"b.hpp", "#pragma once\nvoid f(int);\n"}});
    EXPECT_EQ(again.find("-defines[resolved]-> b.hpp:f\n"), std::string::npos) << again;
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
    // A prototype without a list promises nothing about the parameters: any are its.
    EXPECT_TRUE(c("void f();", "void f(int n) {}"));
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

TEST(CppEntity, AConstOnEitherSideOfItsTypeIsOneType) {
    const auto files = project("struct s;\nint f(const struct s* a, int n);",
                               "int f(struct s const* a, int n) { return n; }", "f(0, 1);");
    EXPECT_EQ(targets(files), Targets{"f.hpp:3"});
    EXPECT_TRUE(defines(files)) << edges(files);
    EXPECT_FALSE(
        defines(project("int f(const char* a);", "int f(char* const a) { return 0; }", "f(0);")))
        << "that is the pointer's";
}

TEST(CppEntity, ATypeSpelledAnotherWayIsStillItsType) {
    const std::string alias = "namespace fs = std::filesystem;\n";
    EXPECT_TRUE(defines(project("namespace n { int f(const std::filesystem::path& p); }",
                                alias + "int n::f(const fs::path& p) { return 1; }", "")));
    const auto files =
        project("namespace n { int f(const std::filesystem::path& p); }",
                alias + "namespace n { int f(const fs::path& p) { return 1; } }", "n::f(\"\");");
    EXPECT_EQ(targets(files), Targets{"f.hpp:2"});
    EXPECT_TRUE(defines(files)) << edges(files);
    // In the file that defines it too.
    EXPECT_EQ(targets({{"f.hpp",
                        "#pragma once\nnamespace n { int f(const std::filesystem::path& p); }\n"},
                       {"main.cpp", "#include \"f.hpp\"\n" + alias +
                                        "namespace n {\nint f(const fs::path& p) { return 1; }\n}\n"
                                        "void run() { n::f(\"\"); }\n"}}),
              Targets{"main.cpp:4"});
    // A member's declaration is in its class: `Row` there, `n::Row` outside.
    EXPECT_TRUE(defines(project("namespace n { struct Row; struct S { void go(Row r); }; }",
                                "void n::S::go(n::Row r) {}", "")));
    EXPECT_TRUE(defines({{"f.hpp", "namespace n { struct Row; struct S { void go(Row r); };\n"
                                   "inline void S::go(n::Row r) {} }\n"}}));
}

TEST(CppEntity, OverloadsWhoseTypesShareANameStaySeparate) {
    // One is defined as it is declared: the other is left for the other.
    const auto both = edges(project("int f(a::Row r); int f(b::Row r);",
                                    "int f(a::Row r) { return 1; }\nusing b::Row;\n"
                                    "int f(Row r) { return 2; }",
                                    ""));
    const std::string one = "f.cpp:f -defines[resolved]-> f.hpp:f\n";
    EXPECT_NE(both.find(one + one), std::string::npos) << both;
    // Which of two is not told.
    EXPECT_FALSE(defines(project("int f(a::Row r); int f(b::Row r);",
                                 "using b::Row;\nint f(Row r) { return 2; }", "")));
    EXPECT_FALSE(defines(project("int f(a::Row r);",
                                 "int f(Row r) { return 1; }\n"
                                 "int f(c::Row r) { return 2; }",
                                 "")));
    // Two paths are two types.
    EXPECT_FALSE(defines(project("int f(a::Row r);", "int f(b::Row r) { return 1; }", "")));
    // Its own file and a header show a function without another declaration.
    EXPECT_FALSE(defines({{"f.cpp", "int f(a::Row r);\nint f(Row r) { return 1; }\n"}}));
    EXPECT_FALSE(defines(
        {{"f.hpp", "int f(a::Row r);\n"}, {"g.hpp", "inline int f(Row r) { return 1; }\n"}}));
    EXPECT_FALSE(defines({{"f.hpp", "struct S { void go(a::Row r); void go(Row r) {} };\n"}}));
    EXPECT_FALSE(defines(project("int f(a::Row r);", "int f(a::Rows r) { return 1; }", "")));
}

TEST(CppEntity, AnAttributeAndAConstOfTheValueChangeNoType) {
    EXPECT_TRUE(
        defines(project("int f(int a);", "int f([[maybe_unused]] int a) { return 1; }", "")));
    EXPECT_TRUE(defines(project("int f(int a);", "int f(const int a) { return 1; }", "")));
    EXPECT_TRUE(defines(project("int f(int* a);", "int f(int* const a) { return 1; }", "")));
    EXPECT_FALSE(defines(project("int f(int** a);", "int f(int* const* a) { return 1; }", "")));
    EXPECT_FALSE(defines(project("int f(V<int*> a);", "int f(V<int* const> a) { return 1; }", "")));
}

TEST(CppEntity, ASecondSpellingArrivingIsFollowed) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    const auto joined = [&] {
        return test::reference_edges(g).find("f.cpp:f -defines[resolved]-> f.hpp:f\n") !=
               std::string::npos;
    };
    test::load(g, project("int f(a::Row r);", "int f(Row r) { return 1; }", "f(1);"));
    EXPECT_TRUE(joined());
    test::feed(g, "g.hpp", "int f(Row r);\n");
    g.settle();
    EXPECT_FALSE(joined());
    g.remove("g.hpp");
    g.settle();
    EXPECT_TRUE(joined());
}

/// `static` may be a macro's: each of these files has a `f` of its own.
TEST(CppEntity, AFileThatDeclaresAndDefinesItHasOne) {
    const std::string own = "INTERNAL int f(int);\nINTERNAL int f(int n) { return n; }\n"
                            "INTERNAL int use(int n) { return f(n); }\n";
    const Files files{{"a.c", own}, {"b.c", own}};
    EXPECT_EQ(targets(files, "a.c:use"), Targets{"a.c:1"});
    EXPECT_EQ(targets(files, "b.c:use"), Targets{"b.c:1"});
    const auto found = edges(files);
    EXPECT_NE(found.find("a.c:f -defines[resolved]-> a.c:f\n"), std::string::npos) << found;
    EXPECT_EQ(found.find("a.c:f -defines[resolved]-> b.c:f\n"), std::string::npos) << found;
    // Two in one file, under an `#if` or not: which is meant nobody knows.
    const Files twice{{"a.c",
                       "int f(int);\n#ifdef X\nint f(int n) { return n; }\n#else\n"
                       "int f(int n) { return 0; }\n#endif\nint use(int n) { return f(n); }\n"},
                      {"b.c", "int f(int n) { return 1; }\n"}};
    EXPECT_FALSE(defines(twice)) << edges(twice);
}

TEST(CppEntity, ASecondDefinitionArrivingAndLeavingIsFollowed) {
    const auto files =
        project("namespace n { void f(int); }", "namespace n { void f(int a) {} }", "n::f(1);");
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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

/// `graph-lite.h` in a nested project's include directory, named bare.
TEST(CppEntity, ABareQuotedIncludeFindsTheOneIncludeDirectory) {
    Files files{{"lib/include/api.h", "#pragma once\nvoid f(int);\n"},
                {"lib/src/api.cpp", "#include \"api.h\"\nvoid f(int n) {}\n"},
                {"main.cpp", "#include \"api.h\"\nvoid run() { f(1); }\n"}};
    EXPECT_EQ(targets(files), Targets{"lib/include/api.h:2"});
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
    EXPECT_EQ(target("\"own.h\""), Targets{"lib/include/own.h:2"});
    for (const char* include :
         {"<own.h>", "\"zlib.h\"", "<openssl/ssl.h>", "<byteswap.h>", "\"byteswap.h\""}) {
        for (const auto& t : target(include)) {
            EXPECT_TRUE(t.starts_with("? ")) << include << ' ' << t;
        }
    }
}

// ADR 0020: the edge goes to the entity's row in the file that calls it.
TEST(CppEntity, ACallAboveTheDefinitionIsTheFilesOwn) {
    for (const std::string file : {"main.c", "main.cpp"}) {
        EXPECT_EQ(targets({{"a.h", "void fix(int n);\nextern int level;\n"},
                           {file, "#include \"a.h\"\nvoid run(void) { fix(level); }\n"
                                  "void fix(int n) {}\nint level = 3;\n"}},
                          file + ":run"),
                  (Targets{file + ":3", file + ":4"}));
    }
    EXPECT_EQ(targets({{"a.h", "namespace app { void mend(int n); }\n"},
                       {"main.cpp", "#include \"a.h\"\nvoid run() { app::mend(1); }\n"
                                    "void app::mend(int n) {}\n"}}),
              Targets{"main.cpp:3"});
}

TEST(CppEntity, AVariableDeclaredExternCIsDefinedElsewhere) {
    const auto joined = [](const std::string& declared) {
        return defines(
            {{"a.hpp", declared + "\n"}, {"a.cpp", "#include \"a.hpp\"\nint level = 3;\n"}});
    };
    EXPECT_TRUE(joined("extern \"C\" int level;"));
    EXPECT_FALSE(joined("extern \"C\" { int level; }")); // two definitions
    EXPECT_TRUE(joined("extern \"C\" { extern int level; }"));
}

} // namespace
