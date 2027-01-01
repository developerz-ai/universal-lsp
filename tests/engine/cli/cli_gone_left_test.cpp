// What of a file is still there after a diff, and who may have meant what is not. Taken for there,
// a definition is on no list: nobody looks for who calls it.
#include "gone_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

const std::string kTill = "--- a/app/till.py\n+++ b/app/till.py\n";
const std::string kUsesDelta = "from app.till import delta\n\n\ndef test_d():\n    delta(1)\n";

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// The index has nothing of such a file but its name, and the text before the diff was not read.
TEST_F(CliGone, OfAFileThatDefinesNothingAnyMoreEachDefinitionIsGone) {
    index({{"app/__init__.py", ""},
           {"app/till.py", "# nothing left\n"},
           {"tests/test_delta.py", kUsesDelta}});
    const Paths uses{"delta tests/test_delta.py:1", "delta tests/test_delta.py:5"};
    const std::string diff =
        kTill + "@@ -1,2 +1 @@\n-def delta(x):\n-    return x\n+# nothing left\n";
    EXPECT_EQ(still_written(diff), uses);
    EXPECT_TRUE(has(run({"impact", "--diff", "-"}, diff).out, "(app/till.py:1 before the diff)"));
    // Nor is it known by lines that the file does not have.
    EXPECT_EQ(still_written(kTill + "@@ -1,2 +1 @@\n-def delta(x):\n-    return x\n+# nothing\n"),
              uses);
}

// A bundle defines what it did, and the index does not know: it was not parsed.
TEST_F(CliGone, OfAFileThatIsNotReadAnyMoreNothingIsSaid) {
    std::string wide = "function delta(){return 1}";
    for (int i = 0; i < 1000; ++i) {
        wide += "var a" + std::to_string(i) + "=[" + std::to_string(i) + "];";
    }
    index({{"web/till.js", wide + "\n"}, {"web/use.js", "delta();\n"}});
    EXPECT_EQ(still_written("--- a/web/till.js\n+++ b/web/till.js\n@@ -1 +1 @@\n"
                            "-function delta() { return 1; }\n+" +
                            wide + "\n"),
              Paths{});
}

// The type is where the file is now, and so is what moved with it. What the same diff takes out of
// it is nowhere, and was told as little.
// `reset` of a.c is no other file's: one that all may call may have gone to b.c, a static one not.
TEST_F(CliGone, AStaticFunctionIsGoneWhateverAnotherFileCallsItsOwn) {
    for (const std::string is : {"static void", "void"}) {
        index({{"src/a.c", "int one(void) {\n    return 2;\n}\n"},
               {"src/b.c", is + " reset(void) {\n}\n\nvoid run(void) {\n    reset();\n}\n"}});
        const auto r = run({"impact", "--diff", "-", "--json"},
                           "--- a/src/a.c\n+++ b/src/a.c\n@@ -1,6 +1,3 @@\n-" + is +
                               " reset(void) {\n-}\n-\n int one(void) {\n-    return 1;\n"
                               "+    return 2;\n }\n");
        const auto json = r.json();
        const auto gone = json.root().require("data").require("gone").elements();
        if (is == "void") {
            EXPECT_TRUE(gone.empty()) << r.out;
            continue;
        }
        ASSERT_EQ(gone.size(), 1U) << r.out;
        EXPECT_EQ(gone[0].require("name").as_string(), "reset");
        EXPECT_EQ(gone[0].require("path").as_string(), "src/a.c");
        EXPECT_TRUE(gone[0].require("uses").elements().empty()) << r.out;
    }
}

TEST_F(CliGone, AMethodThatWentWhileItsFileMovedIsGone) {
    index({{"app/__init__.py", ""},
           {"app/desk.py", "class Till:\n    def shut(self):\n        return 1\n"},
           {"tests/test_t.py", "from app.desk import Till\n\n\ndef test_t():\n"
                               "    assert Till().open()\n    assert Till().shut()\n"}});
    EXPECT_EQ(still_written("diff --git a/app/till.py b/app/desk.py\nsimilarity index 60%\n"
                            "rename from app/till.py\nrename to app/desk.py\n--- a/app/till.py\n"
                            "+++ b/app/desk.py\n@@ -1,5 +1,3 @@\n class Till:\n"
                            "-    def open(self):\n-        return 1\n     def shut(self):\n"
                            "         return 1\n"),
              Paths{"Till.open tests/test_t.py:5"});
}

// What it said in Python was read as the TypeScript that it is now, where it defines nothing.
TEST_F(CliGone, WhatWentWhileItsFileCameToAnotherLanguageIsGone) {
    index({{"app/__init__.py", ""},
           {"app/till.ts", "export function alpha() {\n  return 1;\n}\n"},
           {"tests/test_delta.py", kUsesDelta}});
    EXPECT_EQ(still_written("diff --git a/app/till.py b/app/till.ts\nsimilarity index 50%\n"
                            "rename from app/till.py\nrename to app/till.ts\n--- a/app/till.py\n"
                            "+++ b/app/till.ts\n@@ -1,2 +1,3 @@\n-def delta(x):\n-    return x\n"
                            "+export function alpha() {\n+  return 1;\n+}\n"),
              (Paths{"delta tests/test_delta.py:1", "delta tests/test_delta.py:5"}));
}

const std::string kJava = "src/main/java/shop/P.java";
const Files kOverloads{
    {kJava, "package shop;\nclass P {\n  static int parse(double d) { return 2; }\n}\n"},
    {"src/test/java/shop/PTest.java",
     "package shop;\nclass PTest {\n  @Test void t() { P.parse(1); }\n"
     "  @Test void u() { P.parse(1.5); }\n}\n"}};
const std::string kJavaHead = "--- a/" + kJava + "\n+++ b/" + kJava + "\n";

// `parse(double)` has the same whole name, and `parse(int)` was taken for it.
TEST_F(CliGone, AnOverloadThatWentIsNotTheOneThatStays) {
    index(kOverloads);
    const Paths uses{"P.parse src/test/java/shop/PTest.java:3",
                     "P.parse src/test/java/shop/PTest.java:4"};
    const std::string diff = kJavaHead + "@@ -1,5 +1,4 @@\n package shop;\n class P {\n"
                                         "-  static int parse(int i) { return 1; }\n"
                                         "   static int parse(double d) { return 2; }\n }\n";
    EXPECT_EQ(still_written(diff), uses);
    const auto told = run({"impact", "--diff", "-"}, diff);
    EXPECT_TRUE(has(told.out, "; 1 definition may be gone, still written in 1 file\n")) << told.out;
    // The same by the lines of a hunk alone, which the file does not have.
    EXPECT_EQ(still_written(kJavaHead + "@@ -2,4 +2,3 @@\n class P {\n"
                                        "-  static int parse(int i) { return 1; }\n"
                                        "   static int parse(long l) { return 9; }\n }\n"),
              uses);
}

// By the lines of a hunk alone one `parse` went and one came, so nothing was gone: but it came to
// another class.
TEST_F(CliGone, AnOverloadThatWentToAnotherClassIsNotBack) {
    index(kOverloads);
    const auto moved = [](const std::string& to) {
        return kJavaHead +
               "@@ -2,6 +2,6 @@\n class P {\n-  static int parse(int i) { return 1; }\n" +
               (to == "P" ? "+  static int parse(int n) { return 3; }\n" : "") +
               "   static int parse(long l) { return 9; }\n }\n class Desk {\n" +
               (to == "Desk" ? "+  static int parse(int i) { return 1; }\n" : "") + " }\n";
    };
    EXPECT_EQ(still_written(moved("Desk")), (Paths{"P.parse src/test/java/shop/PTest.java:3",
                                                   "P.parse src/test/java/shop/PTest.java:4"}));
    EXPECT_EQ(still_written(moved("P")), Paths{});
}

TEST_F(CliGone, AnOverloadThatTakesSomethingElseSinceIsStillThere) {
    index(kOverloads);
    EXPECT_EQ(still_written(kJavaHead + "@@ -2,3 +2,3 @@\n class P {\n"
                                        "-  static int parse(int i) { return 2; }\n"
                                        "+  static int parse(double d) { return 2; }\n }\n"),
              Paths{});
}

// Two of one name in C++: overloads, or a function and its declaration.
TEST_F(CliGone, OfTwoOfOneNameTheTypesSayWhetherOneIsGone) {
    index({{"pick.hpp", "#pragma once\ninline int pick(const char* s) { return 2; }\n"},
           {"use.cpp", "#include \"pick.hpp\"\nint go() { return pick(1); }\n"},
           {"own.cpp", "int count(int i) { return i; }\nint twice() { return count(2); }\n"}});
    EXPECT_EQ(still_written("--- a/pick.hpp\n+++ b/pick.hpp\n@@ -1,3 +1,2 @@\n #pragma once\n"
                            "-inline int pick(int i) { return 1; }\n"
                            " inline int pick(const char* s) { return 2; }\n"),
              Paths{"pick use.cpp:2"});
    EXPECT_EQ(still_written("--- a/own.cpp\n+++ b/own.cpp\n@@ -1,2 +1 @@\n-int count(int);\n"
                            " int count(int i) { return i; }\n"),
              Paths{});
}

// Its declaration takes the changed type for certain, and its body writes what is gone: a guess
// beside that is no second dependent.
TEST_F(CliGone, AFunctionThatIsProvenByItsDeclarationIsNoGuessByItsBody) {
    index({{"a.hpp", "struct Till final {\n  int n;\n};\n\n// the desk\nvoid desk(Till t);\n"},
           {"desk.cpp", "#include \"a.hpp\"\nvoid desk(Till t) { lost(t); }\n"}});
    const auto r = run({"impact", "--allow-heuristic", "--json", "--diff", "-"},
                       "--- a/a.hpp\n+++ b/a.hpp\n@@ -1,8 +1,6 @@\n-struct Till {\n"
                       "+struct Till final {\n   int n;\n };\n \n-void lost(Till t);\n-\n"
                       " // the desk\n void desk(Till t);\n");
    std::vector<bool> guessed;
    const auto json = r.json();
    for (const auto& each : json.root().require("data").require("dependents").elements()) {
        if (const auto name = each.field("name"); name.present() && name.as_string() == "desk") {
            guessed.push_back(each.require("heuristic").as_bool());
        }
    }
    EXPECT_EQ(guessed, std::vector<bool>{false}) << r.out;
}

// Only pytest looks at what a parameter is called.
TEST_F(CliGone, AParameterOfAnyOtherFunctionAsksForNoFixture) {
    index(
        {{"tests/conftest.py", "import pytest\n\n\n@pytest.fixture\ndef drawer():\n    return 1\n\n"
                               "\n@pytest.fixture\ndef desk(store):\n    return store\n"},
         {"tests/test_till.py", "def test_t(store):\n    assert store\n"},
         {"app/receipt.py", "def format_receipt(store):\n    return str(store)\n"}});
    EXPECT_EQ(still_written("--- a/tests/conftest.py\n+++ b/tests/conftest.py\n@@ -4,3 +4,3 @@\n"
                            " @pytest.fixture\n-def store():\n+def drawer():\n     return 1\n"),
              (Paths{"store tests/conftest.py:10", "store tests/test_till.py:1"}));
}

// 70 modules hand it on, and no more than 64 are looked at.
TEST_F(CliGone, WhereMoreFilesHandItOnThanAreLookedAtItMayBeAUse) {
    const auto module = [](int i) { return "m" + std::to_string(100 + i); };
    Files files{{"app/__init__.py", ""},
                {"app/till.py", "def delta_two(x):\n    return x + 1\n"},
                {"app/" + module(69) + ".py", "from app.till import delta\n"},
                {"tests/test_far.py",
                 "from app." + module(0) + " import delta\n\n\ndef test_d():\n    delta(1)\n"}};
    for (int i = 0; i < 69; ++i) {
        files.emplace_back("app/" + module(i) + ".py", "from app." + module(i + 1) + " import *\n");
    }
    index(files);
    EXPECT_EQ(
        still_written(kTill + "@@ -1,2 +1,2 @@\n-def delta(x):\n+def delta_two(x):\n"
                              "     return x + 1\n"),
        (Paths{"delta app/m169.py:1", "delta tests/test_far.py:1", "delta tests/test_far.py:5"}));
}

} // namespace
} // namespace ulsp::test
