// What the C++ grammar reads as a function's declaration and is none: a macro, a friend.
#include "cpp_targets.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Targets;
using test::targets_in;

bool holds(const Targets& all, const std::string& one) {
    return std::ranges::find(all, one) != all.end();
}

std::vector<std::string> definitions(const std::string& source) {
    const auto f = test::extract("cpp", source);
    std::vector<std::string> out;
    for (const auto name : f.defs.qualified_name) {
        out.emplace_back(f.str(name));
    }
    return out;
}

TEST(CppNotFunctions, AMacroUsedInAClassIsNoMethodOfIt) {
    const std::string source = "#define NO_COPY(x) x(const x&) = delete\n"
                               "class Store {\n  NO_COPY(Store);\n  void run();\n};\n";
    EXPECT_EQ(definitions(source), (std::vector<std::string>{"NO_COPY", "Store", "Store::run"}));
    EXPECT_TRUE(holds(targets_in(source, "main.cpp:Store"), "main.cpp:1"));
}

TEST(CppNotFunctions, AConstructorIsAMethodAndNoUseOfItsClass) {
    using Names = std::vector<std::string>;
    EXPECT_EQ(definitions("class Store {\n  Store();\n  explicit Store(int n);\n};\n"),
              (Names{"Store", "Store::Store", "Store::Store"}));
    EXPECT_EQ(definitions("template <class T> struct Box {\n  template <class U> Box(U u);\n"
                          "#if A\n  Box();\n#endif\n};\n"),
              (Names{"Box", "Box::Box", "Box::Box"}));
    EXPECT_EQ(definitions("template <> struct Box<int> {\n  Box(int n);\n};\n"),
              (Names{"Box<int>", "Box<int>::Box"}));
    EXPECT_EQ(definitions("template <class T> struct Box {\n};\nBox(int) -> Box<int>;\n").size(),
              2U);
    EXPECT_EQ(targets_in("class Store {\n  Store();\n};\n", "main.cpp:Store"), Targets{});
}

// --- `Q_PROPERTY(...)`

const std::string kWidget = "class Row {\n};\nclass Widget : public QObject {\n  Q_OBJECT\n"
                            "  Q_PROPERTY(Row row READ row\n             WRITE setRow)\n"
                            "  Q_PROPERTY(int size READ size)\npublic:\n  Row row() const;\n"
                            "  void setRow(Row r);\n  int size() const;\n};\n";

TEST(CppNotFunctions, AMacroWithoutASemicolonIsNoMethod) {
    EXPECT_EQ(definitions(kWidget), (std::vector<std::string>{"Row", "Widget", "Widget::row",
                                                              "Widget::setRow", "Widget::size"}));
}

/// What `READ` and `WRITE` name is used by the class; the property's own name is no use.
TEST(CppNotFunctions, APropertyUsesItsTypeAndItsMethods) {
    EXPECT_EQ(targets_in(kWidget, "main.cpp:Widget"),
              (Targets{"main.cpp:1", "main.cpp:10", "main.cpp:11", "main.cpp:9"}));
    EXPECT_EQ(targets_in("class Widget {\n  Q_PROPERTY(int size MEMBER other)\n  int size();\n"
                         "};\n",
                         "main.cpp:Widget"),
              Targets{});
}

// --- `friend int scale(const Dec& d);`

TEST(CppNotFunctions, AFriendIsDeclaredElsewhere) {
    EXPECT_EQ(definitions("namespace s {\nstruct Other {\n  int run(int);\n};\nclass Dec {\n"
                          "  friend int scale(int m, const Dec& d);\n"
                          "  friend Dec& next(Dec& d);\n  friend int Other::run(int);\n"
                          "  friend bool operator==(const Dec&, const Dec&);\n"
                          "  template <class U> friend void swap(U& a, Dec& b);\n};\n"
                          "int scale(int m, const Dec& d);\n}\n"),
              (std::vector<std::string>{"s", "s::Other", "s::Other::run", "s::Dec", "s::scale"}));
}

TEST(CppNotFunctions, AFriendWithABodyIsDefinedThere) {
    EXPECT_EQ(definitions("class Dec {\n  friend int inner(const Dec& d) { return 1; }\n};\n"),
              (std::vector<std::string>{"Dec", "Dec::inner"}));
}

/// The one function, whatever class it is a friend of.
TEST(CppNotFunctions, ACallMeansTheFunctionAndNotTheFriend) {
    EXPECT_EQ(targets_in("namespace s {\nclass Dec {\n  friend int scale(int m, const Dec& d);\n"
                         "};\nint scale(int m, const Dec& d);\n"
                         "int run(const Dec& d) { return scale(2, d); }\n}\n",
                         "main.cpp:s::run"),
              (Targets{"main.cpp:2", "main.cpp:5"}));
}

// --- `TEST_CASE("reads a frame") {`

/// doctest's and Catch2's tests are functions, as GoogleTest's `TEST(Suite, Name) {` is.
TEST(CppNotFunctions, ATestNamedByATextIsATest) {
    const std::string source = "struct Fix {\n};\nint run(int n);\n"
                               "TEST_CASE(\"reads a frame\") {\n  int n = 1;\n"
                               "  SECTION(\"empty\") {\n    run(n);\n  }\n}\n"
                               "TEST_CASE_FIXTURE(Fix, \"fixed\") {\n  run(2);\n}\n";
    const auto f = test::extract("cpp", source);
    EXPECT_FALSE(f.syntax_errors);
    EXPECT_EQ(definitions(source),
              (std::vector<std::string>{"Fix", "run", "TEST_CASE", "TEST_CASE_FIXTURE"}));
    ASSERT_EQ(f.tests.size(), 2U);
    EXPECT_EQ(f.str(f.tests.name[0]), "(\"reads a frame\")");
    EXPECT_EQ(targets_in(source, "main.cpp:TEST_CASE"), Targets{"main.cpp:3"});
    EXPECT_EQ(targets_in(source, "main.cpp:TEST_CASE_FIXTURE"),
              (Targets{"main.cpp:1", "main.cpp:3"}));
}

} // namespace
