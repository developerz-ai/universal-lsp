// `void setup();` of C says nothing of what `setup` takes. A name of C has one function: it is a
// declaration of the one definition there is, whatever that takes. In C++ it takes nothing.
#include "cpp_targets.hpp"
#include "edge_cases.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;
using test::Files;
using test::targets;
using test::Targets;

const std::string kInclude = "#include \"setup.h\"\n";

/// Of `setup` in `from`, defined there, to the line `void setup();` of setup.h.
EdgeCase to_header(const char* what, const std::string& path, const std::string& text,
                   const std::string& expected, Files more = {}) {
    more.emplace("setup.h", "void setup();\n");
    more.emplace(path, text);
    return {what, more, path + ":setup", "setup.h:setup", expected};
}

const std::vector<EdgeCase>& cases() {
    static const std::vector<EdgeCase> kCases{
        to_header("defined with empty brackets", "setup.c", kInclude + "void setup() {}\n",
                  "certain"),
        to_header("defined with void", "setup.c", kInclude + "void setup(void) {}\n", "certain"),
        to_header("defined with a parameter", "setup.c", kInclude + "void setup(int n) {}\n",
                  "certain"),
        to_header("defined in the old way", "setup.c", kInclude + "void setup(n) int n; {}\n",
                  "certain"),
        // Such a declaration is of no function that takes any number (C17, 6.7.6.3).
        to_header("defined to take any number", "setup.c", kInclude + "void setup(int n, ...) {}\n",
                  "none"),
        {"declared in a file of C",
         {{"setup.c", "void setup(int n) {}\n"},
          {"main.c", "extern void setup();\nvoid run(void) { setup(1); }\n"}},
         "setup.c:setup",
         "main.c:setup",
         "certain"},
        to_header("static in another file", "own.c", "static void setup() {}\n", "none"),
        to_header("static by its declaration alone", "own.c",
                  "static void setup();\nvoid setup() {}\n", "none"),
        to_header("static by the header's declaration", "setup.c",
                  kInclude + "void setup(int n) {}\n", "certain",
                  {{"setup.h", "static void setup();\n"}}),
        to_header("static in a header that another file reads", "own.c", "void setup(int n) {}\n",
                  "none", {{"setup.h", "static void setup();\n"}}),
        to_header("static in each of two that read it", "setup.c",
                  kInclude + "void setup(int n) {}\n", "none",
                  {{"setup.h", "static void setup();\n"},
                   {"own.c", kInclude + "void setup(int n) {}\n"}}),
        to_header("beside a static one of another file", "setup.c", kInclude + "void setup() {}\n",
                  "certain", {{"own.c", "static void setup();\nvoid setup() {}\n"}}),
        to_header("defined twice", "setup.c", kInclude + "void setup() {}\n", "none",
                  {{"other.c", "void setup() {}\n"}}),
        to_header("defined twice, for other arguments", "setup.c", kInclude + "void setup() {}\n",
                  "none", {{"other.c", "void setup(int n) {}\n"}}),
        {"defined twice, and declared beside one",
         {{"setup.c", "void setup();\nvoid setup(int n) {}\n"}, {"b.c", "void setup(long n) {}\n"}},
         "setup.c:setup",
         "setup.c:setup",
         "certain"},
        to_header("a variable of that name", "other.c", "int setup = 1;\n", "none"),
        // A header that C and C++ share is read as C: what C++ defines takes nothing, or it is an
        // overload.
        to_header("defined in C++", "setup.cpp", kInclude + "void setup() {}\n", "certain"),
        to_header("defined in C++ with a parameter", "setup.cpp",
                  kInclude + "void setup(int n) {}\n", "none"),
        to_header("defined in C++ as a template", "setup.cpp",
                  kInclude + "template <class T> void setup() {}\n", "none"),
        {"declared in C++",
         {{"setup.hpp", "void setup();\n"}, {"setup.cpp", "void setup(int n) {}\n"}},
         "setup.cpp:setup",
         "setup.hpp:setup",
         "none"},
        {"an #if around the only parameter",
         {{"setup.h", "void setup(\n#ifdef B\nint n\n#endif\n);\n"},
          {"setup.cpp", kInclude + "void setup() {}\n"}},
         "setup.cpp:setup",
         "setup.h:setup",
         "none"},
        {"an #if beside a parameter",
         {{"setup.h", "void setup(int a\n#ifdef B\n, int b\n#endif\n);\n"},
          {"setup.cpp", kInclude + "void setup() {}\n"}},
         "setup.cpp:setup",
         "setup.h:setup",
         "none"},
    };
    return kCases;
}

TEST(COpenParameters, AreOfTheOneDefinition) {
    for (const EdgeCase& c : cases()) {
        EXPECT_EQ(test::edge(c), c.expected) << c.what;
    }
}

TEST(COpenParameters, ACallIsCertainFromEveryFile) {
    const Files files{{"setup.h", "void setup();\n"},
                      {"setup.c", kInclude + "void setup() {}\nvoid here(void) { setup(); }\n"},
                      {"main.c", kInclude + "void run(void) { setup(); }\n"},
                      {"far.c", "extern void setup();\nvoid far(void) { setup(); }\n"},
                      {"use.cpp", kInclude + "void use() { setup(); }\n"}};
    EXPECT_EQ(targets(files, "setup.c:here"), Targets{"setup.c:2"});
    EXPECT_EQ(targets(files, "main.c:run"), Targets{"setup.h:1"});
    EXPECT_EQ(targets(files, "far.c:far"), Targets{"far.c:1"});
    EXPECT_EQ(targets(files, "use.cpp:use"), Targets{"setup.h:1"});
}

// An overload that C++ defines beside it is none that the header declares.
TEST(COpenParameters, AnOverloadOfCppStaysApart) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"setup.h", "void setup();\n"},
                   {"setup.cpp", kInclude + "void setup() {}\nvoid setup(int n) {}\n"}});
    const auto edges = test::reference_edges(g);
    const std::string joined = "setup.cpp:setup -defines[resolved]-> setup.h:setup\n";
    const auto at = edges.find(joined);
    ASSERT_NE(at, std::string::npos) << edges;
    EXPECT_EQ(edges.find(joined, at + 1), std::string::npos) << edges;
}

TEST(COpenParameters, ASecondDefinitionArrivingAndLeavingIsFollowed) {
    Files files{{"setup.h", "void setup();\n"},
                {"setup.c", kInclude + "void setup(int n) {}\n"},
                {"main.c", kInclude + "void run(void) { setup(1); }\n"}};
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto follows = [&](const std::string& path, const std::string& text) {
        test::feed(g, path, text);
        g.settle();
        files[path] = text;
        graph::CodeGraph fresh{parse::LanguageRegistry::builtin()};
        test::load(fresh, files);
        const auto edges = test::reference_edges(g);
        EXPECT_EQ(edges, test::reference_edges(fresh)) << path << "\n" << text;
        return edges.find("setup.c:setup -defines[resolved]-> setup.h:setup\n") !=
               std::string::npos;
    };
    EXPECT_FALSE(follows("other.c", "void setup(long n) {}\n"));
    EXPECT_TRUE(follows("other.c", "static void setup(long n);\nvoid setup(long n) {}\n"));
    EXPECT_FALSE(follows("setup.h", "void setup(long n);\n"));
    EXPECT_TRUE(follows("setup.h", "void setup();\n"));
}

} // namespace
