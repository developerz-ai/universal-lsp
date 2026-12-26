// The type a C++ path leads through (`Store` of `Store::open()`), behind an arrow, and by a
// name a function gives it.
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

// --- `Store::`

TEST(CppHeads, APathUsesTheClassItLeadsThrough) {
    const std::string store = "struct Store {\n  static void open();\n"
                              "  static const int kMax = 1;\n};\n"
                              "enum class Mode {\n  ro };\nusing Shop = Store;\n";
    EXPECT_EQ(targets_in(store + "void run() { Store::open(); }\n"),
              (Targets{"main.cpp:1", "main.cpp:2"}));
    EXPECT_EQ(targets_in(store + "int run() { return Store::kMax; }\n"),
              (Targets{"main.cpp:1", "main.cpp:3"}));
    EXPECT_EQ(targets_in(store + "Mode run() { return Mode::ro; }\n"),
              (Targets{"main.cpp:5", "main.cpp:6"}));
    EXPECT_TRUE(holds(targets_in(store + "void run() { Shop::open(); }\n"), "main.cpp:7"));
}

TEST(CppHeads, AMemberWrittenOutsideNamesItsClass) {
    const Files files{{"store.hpp", "#pragma once\nstruct Store {\n  int size();\n};\n"},
                      {"main.cpp", "#include \"store.hpp\"\nint Store::size() { return 1; }\n"}};
    EXPECT_EQ(targets(files, "main.cpp:Store::size"), Targets{"store.hpp:2"});
}

TEST(CppHeads, EverySegmentThatIsAClassIsUsed) {
    EXPECT_EQ(targets_in("namespace app {\nstruct Store {\n  struct Row {\n"
                         "    static void make(); };\n};\n}\n"
                         "void run() { app::Store::Row::make(); }\n"),
              (Targets{"main.cpp:2", "main.cpp:3", "main.cpp:4"}));
}

TEST(CppHeads, ANamespaceIsNoUse) {
    EXPECT_EQ(targets_in("namespace io {\nvoid f();\n}\nnamespace short_io = io;\n"
                         "void run() { io::f(); short_io::f(); }\n"),
              Targets{"main.cpp:2"});
}

/// The nearest `io` is the namespace: whatever else is called that is not meant.
TEST(CppHeads, ANearerNamespaceHidesAClassFurtherOut) {
    const auto found = targets_in("struct io {\n  static void f(); };\n"
                                  "namespace app {\nnamespace io {\nvoid f();\n}\n"
                                  "void run() { io::f(); }\n}\n",
                                  "main.cpp:app::run");
    EXPECT_FALSE(holds(found, "main.cpp:1")) << testing::PrintToString(found);
    EXPECT_TRUE(holds(found, "main.cpp:5")) << testing::PrintToString(found);
}

TEST(CppHeads, ATemplateParameterIsNoClassOfItsName) {
    EXPECT_EQ(targets_in("struct T {\n  static void f(); };\n"
                         "template <class T> void run() { T::f(); }\n"),
              Targets{"? main.cpp:2"}); // never the class
}

/// Before `::` no variable is looked up, whatever a library's `json` is.
TEST(CppHeads, AVariableIsNoHeadOfAPath) {
    EXPECT_EQ(targets_in("struct Use {\n  json::value v;\n  int json;\n"
                         "  void go() { json::parse(1); }\n};\n",
                         "main.cpp:Use::go"),
              Targets{});
    EXPECT_EQ(targets_in("int json;\nvoid run() { json::parse(1); }\n"), Targets{});
}

/// Nor is the namespace itself used, where it is called what a function in it is.
TEST(CppHeads, ANamespaceCalledLikeAFunctionIsNoUse) {
    EXPECT_EQ(targets_in("namespace app {\nnamespace parse {\nint parse(int);\n}\n"
                         "int run() { return parse::parse(1); }\n}\n",
                         "main.cpp:app::run"),
              Targets{"main.cpp:3"});
}

TEST(CppHeads, AClassNoIncludeShowsIsACandidate) {
    const auto found = targets(Files{{"store.hpp", "struct Store {\n  static void open();\n};\n"},
                                     {"main.cpp", "void run() { Store::open(); }\n"}});
    EXPECT_FALSE(holds(found, "store.hpp:1")) << testing::PrintToString(found);
}

// --- `-> Store`, `using Local = Store;`

TEST(CppHeads, ATrailingReturnTypeIsAUse) {
    EXPECT_EQ(targets_in("struct Row {\n};\nauto run() -> Row;\n"), Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in("struct Row {\n};\nauto run(int a) noexcept -> const Row&;\n"),
              Targets{"main.cpp:1"});
    EXPECT_EQ(targets_in("namespace app {\nstruct Row {\n};\n}\nauto run() -> app::Row*;\n"),
              Targets{"main.cpp:2"});
    EXPECT_EQ(targets_in("struct Box {\n  using Row = int;\n  auto run() const -> Row;\n};\n",
                         "main.cpp:Box::run"),
              Targets{"main.cpp:2"});
    // Behind an object's arrow it is a member still.
    EXPECT_EQ(targets_in("struct Row {\n  int id;\n};\nstruct id {\n};\n"
                         "int run(Row* row) { return row->id; }\n"),
              (Targets{"main.cpp:1", "main.cpp:2"}));
}

TEST(CppHeads, AnAliasInAFunctionIsUsedThere) {
    EXPECT_EQ(targets_in("struct Row {\n};\nvoid run() {\n  using Local = Row;\n"
                         "  Local x; }\n"),
              Targets{"main.cpp:4"});
}

TEST(CppHeads, AnAliasOfAnotherBlockIsNotMeant) {
    const auto found = targets_in("struct Local {\n};\nstruct Row {\n};\nvoid run() {\n"
                                  "  {\n    using Local = Row; }\n  Local x; }\n");
    EXPECT_TRUE(holds(found, "main.cpp:1")) << testing::PrintToString(found);
    EXPECT_FALSE(holds(found, "main.cpp:7")) << testing::PrintToString(found);
}

/// Godot's `class _WARN_UNUSED_ SelfList { class List {...}; };`: the class in it is no other
/// file's `List`.
TEST(CppHeads, AMacroBeforeAClassesNameLeavesWhatIsInItThere) {
    for (const std::string macro : {"WARN", "_WARN_UNUSED_"}) {
        const Files files{{"self_list.hpp", "#pragma once\nclass " + macro +
                                                " SelfList {\npublic:\n" +
                                                "  class List {\n    int n; };\n};\n"},
                          {"list.hpp", "#pragma once\nclass " + macro + " List {\npublic:\n" +
                                           "  int size() { return 0; }\n};\n"},
                          {"main.cpp", "#include \"self_list.hpp\"\n#include \"list.hpp\"\n"
                                       "int run(List *all) { return all->size(); }\n"}};
        EXPECT_EQ(targets(files), (Targets{"list.hpp:2", "list.hpp:4"})) << macro;
    }
}

/// Godot's LightStorage: a macro and a type with a path before each method.
TEST(CppHeads, AMacroBeforeAMethodLeavesTheClassWhole) {
    EXPECT_EQ(targets_in("struct Row {\n  int kind;\n};\n"
                         "class Storage {\n"
                         "  _INL_ ns::Kind kind(void *p) {\n    Row *r = find(p);\n"
                         "    return r->kind;\n  }\n"
                         "  _INL_ ns::Kind other(void *p) {\n    return kind(p);\n  }\n"
                         "};\n",
                         "main.cpp:Storage::other"),
              Targets{"main.cpp:5"});
}

/// `int test::open() {` in a file that reads a `namespace test`: a `struct test` of another
/// program is not what it names. Where no namespace of the name is read, it may be.
TEST(CppHeads, ANamespaceInViewIsNoClassOfAnotherProgram) {
    const std::string other = "struct test {};\n";
    EXPECT_EQ(targets(test::Files{{"other.cpp", other},
                                  {"mock.hpp", "namespace test {\nint open(int);\n}\n"},
                                  {"main.cpp", "#include \"mock.hpp\"\nint test::open(int a) {\n"
                                               "  return a; }\n"}},
                      "main.cpp:test::open"),
              Targets{});
    EXPECT_EQ(targets(test::Files{{"other.cpp", "struct test {\n  int open(int); };\n"},
                                  {"main.cpp", "int test::open(int a) {\n  return a; }\n"}},
                      "main.cpp:test::open"),
              Targets{"? other.cpp:1"});
}

} // namespace
