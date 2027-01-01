// A diff that renames or deletes a definition breaks who still calls it, for sure. The index has
// the text after the diff, where nothing of that definition is left, so whoever starts at what the
// index has lists none of them.
#include "gone_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace ulsp::test {
namespace {

const std::string kGoTill = "package till\n\nfunc Alpha() int {\n\treturn 1\n}\n";
const Files kGo{{"go.mod", "module shop\ngo 1.22\n"},
                {"till/alpha_test.go", "package till\n\nimport \"testing\"\n\n"
                                       "func TestAlpha(t *testing.T) { Alpha() }\n"},
                {"till/delta_test.go", "package till\n\nimport \"testing\"\n\n"
                                       "func TestDelta(t *testing.T) { Delta() }\n"},
                {"desk/desk_test.go",
                 "package desk\n\nimport (\n\t\"testing\"\n\t\"shop/till\"\n)\n\n"
                 "func TestDesk(t *testing.T) { till.Delta() }\n"},
                {"desk/own_test.go", "package desk\n\nimport \"testing\"\n\n"
                                     "func TestOwn(t *testing.T) { delta := 1; Delta2(delta) }\n"}};
const std::string kGoHead = "--- a/till/till.go\n+++ b/till/till.go\n";

Files with(Files files, const std::string& path, const std::string& text) {
    files.emplace_back(path, text);
    return files;
}

TEST_F(CliGone, ARenamedFunctionIsLookedForByTheNameItHad) {
    index(with(kGo, "till/till.go", kGoTill + "\nfunc DeltaTwo() int {\n\treturn 2\n}\n"));
    const std::string diff = kGoHead + "@@ -4,5 +4,5 @@ func Alpha() int {\n \treturn 1\n }\n \n"
                                       "-func Delta() int {\n+func DeltaTwo() int {\n \treturn 2\n";
    EXPECT_EQ(still_written(diff),
              (Paths{"Delta desk/desk_test.go:8", "Delta till/delta_test.go:5"}));
    EXPECT_EQ(affected(diff), (Paths{"desk/desk_test.go", "till/delta_test.go"}));
    // No edge can lead there: the resolver was never asked about what is gone.
    EXPECT_EQ(run({"affected", "--sure", "--diff", "-"}, diff).out, "");
}

TEST_F(CliGone, ADeletedFunctionIsToo) {
    index(with(kGo, "till/till.go", kGoTill));
    const std::string diff = kGoHead + "@@ -3,7 +3,3 @@\n func Alpha() int {\n \treturn 1\n }\n"
                                       "-\n-func Delta() int {\n-\treturn 2\n-}\n";
    EXPECT_EQ(still_written(diff),
              (Paths{"Delta desk/desk_test.go:8", "Delta till/delta_test.go:5"}));
    const auto tests = affected(diff);
    EXPECT_NE(std::ranges::find(tests, "till/delta_test.go"), tests.end());
    const auto r = run({"impact", "--diff", "-"}, diff);
    EXPECT_NE(r.out.find("gone: function Delta (till/till.go:7 before the diff), still written at "
                         "desk/desk_test.go:8, till/delta_test.go:5\n"),
              std::string::npos)
        << r.out;
    EXPECT_NE(r.out.find("possible: till/delta_test.go:5\n"), std::string::npos) << r.out;
}

TEST_F(CliGone, OfOnePackageNoFileImportsWhatTheOthersCall) {
    index(
        {{"build.gradle.kts", "plugins { }\n"},
         {"src/main/kotlin/shop/Till.kt", "package shop\n\nfun alpha(): Int {\n  return 1\n}\n\n"
                                          "fun deltaTwo(): Int {\n  return 2\n}\n"},
         {"src/test/kotlin/shop/DeltaTest.kt",
          "package shop\n\nclass DeltaTest {\n  @Test fun d() { delta() }\n}\n"},
         {"src/test/kotlin/mall/MallTest.kt", "package mall\n\nimport shop.delta\n\nclass MallTest "
                                              "{\n  @Test fun a() { delta() }\n}\n"},
         {"src/test/kotlin/mall/OtherTest.kt",
          "package mall\n\nclass OtherTest {\n  @Test fun a(delta: Int) { println(delta) }\n}\n"}});
    const std::string diff =
        "--- a/src/main/kotlin/shop/Till.kt\n+++ b/src/main/kotlin/shop/Till.kt\n"
        "@@ -5,3 +5,3 @@\n }\n \n-fun delta(): Int {\n+fun deltaTwo(): Int {\n";
    EXPECT_EQ(affected(diff),
              (Paths{"src/test/kotlin/mall/MallTest.kt", "src/test/kotlin/shop/DeltaTest.kt"}));
}

const std::string kPython =
    "def alpha(x):\n    return x\n\n\ndef delta_two(x):\n    return x + 1\n";
const std::string kPythonDiff =
    "--- a/app/till.py\n+++ b/app/till.py\n@@ -4,3 +4,3 @@ def alpha(x):\n"
    " \n-def delta(x):\n+def delta_two(x):\n     return x + 1\n";

// The name alone says little: another module has one, a function calls its own so, and a value of
// any class may have such a method.
TEST_F(CliGone, WhatIsProvenToMeanSomethingElseIsLeftOut) {
    index({{"app/__init__.py", ""},
           {"app/till.py", kPython},
           {"app/desk.py", "def delta(x):\n    return 0\n"},
           {"tests/test_alpha.py", "from app.till import alpha\n\n\ndef test_a():\n    alpha(1)\n"},
           {"tests/test_delta.py", "from app.till import delta\n\n\ndef test_d():\n    delta(1)\n"},
           {"tests/test_module.py", "from app import till\n\n\ndef test_m():\n    till.delta(1)\n"},
           {"tests/test_desk.py", "from app.desk import delta\n\n\ndef test_k():\n    delta(1)\n"},
           {"tests/test_local.py", "def test_l():\n    delta = 1\n    assert delta\n"},
           {"tests/test_given.py", "def test_g(row):\n    delta = row\n    assert row.delta()\n"},
           {"tests/test_other.py", "from numpy import delta\n\n\ndef test_o():\n    delta(1)\n"}});
    EXPECT_EQ(still_written(kPythonDiff),
              (Paths{"delta tests/test_delta.py:1", "delta tests/test_delta.py:5",
                     "delta tests/test_module.py:5"}));
    EXPECT_EQ(affected(kPythonDiff),
              (Paths{"tests/test_alpha.py", "tests/test_delta.py", "tests/test_module.py"}))
        << "and who imports the file";
}

// What a function imports is its own: the call beside it means the one that went.
TEST_F(CliGone, AnImportInOneFunctionSaysNothingOfAnother) {
    index(
        {{"app/__init__.py", ""},
         {"app/desk.py", "def delta(x):\n    return 0\n"},
         {"app/till.py", kPython + "\n\ndef near():\n    from app.desk import delta\n"
                                   "    return delta(1)\n\n\ndef far():\n    return delta(1)\n"}});
    EXPECT_EQ(still_written(kPythonDiff), Paths{"delta app/till.py:15"});
}

// A package that hands a name on breaks, and all that takes it from there.
TEST_F(CliGone, WhoTakesItFromAPackageThatHandsItOnIsOnTheWay) {
    index({{"app/__init__.py", "from .till import delta\n"},
           {"app/till.py", kPython},
           {"tests/test_delta.py", "from app import delta\n\n\ndef test_d():\n    delta(1)\n"}});
    EXPECT_EQ(still_written(kPythonDiff),
              (Paths{"delta app/__init__.py:1", "delta tests/test_delta.py:1",
                     "delta tests/test_delta.py:5"}));
    EXPECT_EQ(affected(kPythonDiff), Paths{"tests/test_delta.py"});
}

TEST_F(CliGone, AMethodIsGoneFromItsClassWhereAnotherHasTheName) {
    index({{"app/__init__.py", ""},
           {"app/till.py", "class Till:\n    def shut(self):\n        return 1\n\n\n"
                           "class Desk:\n    def open(self):\n        return 2\n\n\n"
                           "class Drawer:\n    def open(self):\n        return 3\n"},
           {"tests/test_till.py", "def test_t(row):\n    assert row.till().open()\n"},
           {"tests/test_desk.py",
            "from app.till import Desk\n\n\ndef test_d():\n    assert Desk().open()\n"}});
    const std::string diff = "--- a/app/till.py\n+++ b/app/till.py\n@@ -1,7 +1,4 @@\n class Till:\n"
                             "-    def open(self):\n-        return 1\n-\n     def shut(self):\n"
                             "         return 1\n \n";
    EXPECT_EQ(still_written(diff), Paths{"Till.open tests/test_till.py:2"});
    const auto tests = affected(diff);
    EXPECT_NE(std::ranges::find(tests, "tests/test_till.py"), tests.end());
}

TEST_F(CliGone, AFixtureIsAskedForByAParameterOfItsName) {
    index(
        {{"tests/conftest.py", "import pytest\n\n\n@pytest.fixture\ndef drawer():\n    return 1\n"},
         {"tests/test_till.py", "def test_t(store):\n    assert store\n"},
         {"tests/test_desk.py", "def test_d(drawer):\n    assert drawer\n"}});
    const std::string diff = "--- a/tests/conftest.py\n+++ b/tests/conftest.py\n@@ -4,3 +4,3 @@\n"
                             " @pytest.fixture\n-def store():\n+def drawer():\n     return 1\n";
    EXPECT_EQ(still_written(diff), Paths{"store tests/test_till.py:1"});
}

// pytest looks for it in the folder of the test and in those above, and takes the nearest.
TEST_F(CliGone, AFixtureIsGoneFromTheTestsThatWereHandedIt) {
    const std::string fixture = "import pytest\n\n\n@pytest.fixture\ndef ";
    index({{"tests/shop/conftest.py", fixture + "drawer():\n    return 1\n"},
           {"tests/shop/far/test_far.py", "def test_f(store):\n    assert store\n"},
           {"tests/shop/test_marked.py", "import pytest\n\n\n@pytest.mark.usefixtures(\"store\")\n"
                                         "def test_m():\n    assert 1\n"},
           {"tests/shop/test_own.py", "import pytest\n\n\n"
                                      "@pytest.mark.parametrize(\"store\", [1])\n"
                                      "def test_o(store):\n    assert store\n"},
           {"tests/mall/conftest.py", fixture + "store():\n    return 2\n"},
           {"tests/mall/test_receipt.py", "def test_r(store):\n    assert store\n"},
           {"tests/desk/test_desk.py", "def test_d(store):\n    assert store\n"}});
    EXPECT_EQ(still_written("--- a/tests/shop/conftest.py\n+++ b/tests/shop/conftest.py\n"
                            "@@ -4,3 +4,3 @@\n @pytest.fixture\n-def store():\n+def drawer():\n"
                            "     return 1\n"),
              (Paths{"store tests/shop/far/test_far.py:1", "store tests/shop/test_marked.py:4"}));
}

// Every definition of it is still there, and none where the imports say.
TEST_F(CliGone, OfAMovedFileAllIsGoneFromWhereItWas) {
    index({{"app/__init__.py", ""},
           {"app/desk.py", "def alpha():\n    return 1\n"},
           {"tests/test_alpha.py", "from app.till import alpha\n\n\ndef test_a():\n    alpha()\n"},
           {"tests/test_desk.py", "from app.desk import alpha\n\n\ndef test_b():\n    alpha()\n"}});
    const std::string diff = "diff --git a/app/till.py b/app/desk.py\nsimilarity index 100%\n"
                             "rename from app/till.py\nrename to app/desk.py\n";
    EXPECT_EQ(still_written(diff),
              (Paths{"alpha tests/test_alpha.py:1", "alpha tests/test_alpha.py:5"}));
    EXPECT_EQ(affected(diff), (Paths{"tests/test_desk.py", "tests/test_alpha.py"}));
}

const std::string kTillToDesk = "diff --git a/app/till.py b/app/desk.py\nsimilarity index 100%\n"
                                "rename from app/till.py\nrename to app/desk.py\n";

// One statement of the file has it from where it was, the other from where it is.
TEST_F(CliGone, AnImportIsAskedOfItsOwnStatement) {
    index({{"app/__init__.py", ""},
           {"app/desk.py", "def alpha():\n    return 1\n"},
           {"tests/test_both.py", "from app.till import alpha\n\n\ndef test_a():\n"
                                  "    from app.desk import alpha\n    alpha()\n"}});
    EXPECT_EQ(still_written(kTillToDesk), Paths{"alpha tests/test_both.py:1"});
}

// No use of it has the name that is gone, and the import is as broken.
TEST_F(CliGone, AnImportGivesItAnotherName) {
    index({{"app/__init__.py", ""},
           {"app/desk.py", "def alpha():\n    return 1\n"},
           {"tests/test_a.py", "from app.till import alpha as other\n\n\ndef test_a():\n"
                               "    other()\n"},
           {"tests/test_b.py", "from app.desk import alpha as other\n\n\ndef test_b():\n"
                               "    other()\n"}});
    EXPECT_EQ(still_written(kTillToDesk), Paths{"alpha tests/test_a.py:1"});
    index({{"app/desk.ts", "export function alpha() { return 1; }\n"},
           {"a.ts", "import { alpha as other } from './app/till';\nother();\n"},
           {"b.ts", "import { alpha as other } from './app/desk';\nother();\n"},
           {"c.ts", "export { alpha as other } from './app/till';\n"}});
    const std::string moved = "diff --git a/app/till.ts b/app/desk.ts\nsimilarity index 100%\n"
                              "rename from app/till.ts\nrename to app/desk.ts\n";
    EXPECT_EQ(still_written(moved), (Paths{"alpha a.ts:1", "alpha c.ts:1"}));
}

// Both folders have a till, and each file means the one beside it.
TEST_F(CliGone, AFileOfTheSameNameElsewhereIsAnotherOne) {
    const std::string takes = "from .till import delta\n\n\ndef near():\n    return delta(1)\n";
    index({{"app/__init__.py", ""},
           {"app/till.py", kPython},
           {"app/use.py", takes},
           {"mall/__init__.py", "from .till import delta\n"},
           {"mall/till.py", "def delta(x):\n    return 0\n"},
           {"mall/use.py", takes},
           {"tests/test_mall.py", "from mall import delta\n\n\ndef test_m():\n    delta(1)\n"}});
    EXPECT_EQ(still_written(kPythonDiff), (Paths{"delta app/use.py:1", "delta app/use.py:5"}));
    const std::string other = "import { alpha as other } from './till';\nother();\n";
    index({{"app/desk.ts", "export function alpha() { return 1; }\n"},
           {"app/use.ts", other},
           {"mall/till.ts", "export function alpha() { return 2; }\n"},
           {"mall/use.ts", other}});
    const std::string moved = "diff --git a/app/till.ts b/app/desk.ts\nsimilarity index 100%\n"
                              "rename from app/till.ts\nrename to app/desk.ts\n";
    EXPECT_EQ(still_written(moved), Paths{"alpha app/use.ts:1"});
}

TEST_F(CliGone, OfADeletedFileTheDiffHasTheText) {
    index(
        {{"app/__init__.py", ""},
         {"tests/test_alpha.py", "from app.till import alpha\n\n\ndef test_a():\n    alpha()\n"}});
    const std::string diff = "diff --git a/app/till.py b/app/till.py\ndeleted file mode 100644\n"
                             "--- a/app/till.py\n+++ /dev/null\n@@ -1,2 +0,0 @@\n"
                             "-def alpha():\n-    return 1\n";
    EXPECT_EQ(still_written(diff),
              (Paths{"alpha tests/test_alpha.py:1", "alpha tests/test_alpha.py:5"}));
}

// The lines stand elsewhere than the diff says, or nowhere: what it takes out had a name all the
// same.
TEST_F(CliGone, ADiffWithWrongNumbersTakesAwayTheSame) {
    index(
        {{"app/__init__.py", ""},
         {"app/till.py", "import os\n\n\n" + kPython},
         {"tests/test_delta.py", "from app.till import delta\n\n\ndef test_d():\n    delta(1)\n"}});
    EXPECT_EQ(still_written(kPythonDiff),
              (Paths{"delta tests/test_delta.py:1", "delta tests/test_delta.py:5"}));
    const std::string nowhere = "--- a/app/till.py\n+++ b/app/till.py\n@@ -4,2 +4,2 @@\n"
                                "-def delta(x):\n+def delta_three(x):\n     return x + 7\n";
    EXPECT_EQ(still_written(nowhere),
              (Paths{"delta tests/test_delta.py:1", "delta tests/test_delta.py:5"}));
}

// Before the diff is in the index its names are, and the edges say who uses them.
TEST_F(CliGone, NothingIsGoneWhereTheIndexIsOfTheTextBefore) {
    index(
        {{"app/__init__.py", ""},
         {"app/till.py", "def alpha(x):\n    return x\n\n\ndef delta(x):\n    return x + 1\n"},
         {"tests/test_delta.py", "from app.till import delta\n\n\ndef test_d():\n    delta(1)\n"}});
    EXPECT_EQ(still_written(kPythonDiff), Paths{});
    EXPECT_EQ(run({"affected", "--sure", "--diff", "-"}, kPythonDiff).out, "tests/test_delta.py\n");
    // Nor by an edit that leaves each definition its name.
    EXPECT_EQ(still_written("--- a/app/till.py\n+++ b/app/till.py\n@@ -5,2 +5,2 @@\n"
                            "-def delta(y):\n-    return y\n+def delta(x):\n+    return x + 1\n"),
              Paths{});
}

// The file is not the text of the diff, so only the lines of the hunks say what went. They name the
// class, and another class of the file has a method of that name: it was taken for the one that
// went.
TEST_F(CliGone, OfAFewLinesTheClassSaysWhichMethodWent) {
    index({{"app/__init__.py", ""},
           {"app/till.py", "class Till:\n    def shut(self):\n        return 10\n\n\n"
                           "class Desk:\n    def open(self):\n        return 2\n"},
           {"tests/test_till.py", "def test_t(row):\n    assert row.desk().open()\n"}});
    const std::string head = "--- a/app/till.py\n+++ b/app/till.py\n";
    EXPECT_EQ(still_written(head + "@@ -1,5 +1,3 @@\n class Till:\n-    def open(self):\n"
                                   "-        return 1\n     def shut(self):\n         return 9\n"),
              Paths{"Till.open tests/test_till.py:2"});

    // Without the class the `open` that is there may be this one.
    const std::string alone = head + "@@ -2,4 +2,2 @@\n-    def open(self):\n-        return 1\n"
                                     "     def lock(self):\n         return 9\n";
    EXPECT_EQ(still_written(alone), Paths{"open tests/test_till.py:2"});
    const auto told = run({"impact", "--diff", "-"}, alone);
    EXPECT_NE(told.out.find("; 1 definition may be gone, still written in 1 file\n"),
              std::string::npos)
        << told.out;
    EXPECT_NE(
        told.out.find("  gone: function open (app/till.py before the diff; one of the name is "
                      "still there, and may be it), still written at tests/test_till.py:2\n"),
        std::string::npos)
        << told.out;
    const auto json = run({"impact", "--diff", "-", "--json"}, alone).json();
    EXPECT_FALSE(
        json.root().require("data").require("gone").elements()[0].require("certain").as_bool());

    // What the diff has again, or leaves where it is, does not go.
    for (const std::string hunk :
         {"@@ -2,4 +2,4 @@\n-    def open(self):\n-        return 1\n+    def open(self, n):\n"
          "+        return n\n     def lock(self):\n         return 9\n",
          "@@ -5,3 +5,3 @@\n def slug():\n-    x\n+    y\n \n"}) {
        const auto r = run({"impact", "--diff", "-"}, head + hunk);
        EXPECT_EQ(r.out.find("gone"), std::string::npos) << r.out;
    }
}

const std::string kMoved = "similarity index 90%\nrename from ";

// The file has another name, and what is in it is where it was for who does not go by that name.
TEST_F(CliGone, OfAMovedFileNothingIsGoneFromWhoDoesNotNameIt) {
    // One package of Go, of Kotlin, and the one program that C is.
    index(
        {{"go.mod", "module shop\ngo 1.22\n"},
         {"till/b.go", "package till\n\ntype Till struct{}\n\n"
                       "func (t *Till) Open() int { return 1 }\n\nfunc Alpha() int { return 1 }\n"},
         {"till/use.go", "package till\n\nfunc use(x interface{ Open() int }) int {\n"
                         "\treturn x.Open() + Alpha()\n}\n"},
         {"src/B.kt",
          "package shop\n\nfun alpha(): Int { return 1 }\nfun beta(): Int { return 1 }\n"},
         {"src/C.kt", "package shop\n\nfun alpha(x: Int): Int { return 1 }\n"},
         {"src/U.kt", "package mall\n\nimport shop.alpha\n\nfun use() { alpha() }\n"},
         {"lib/b.c", "int helper(void) { return 1; }\nint two(void) { return 2; }\n"},
         {"lib/c.c", "int helper(void) { return 7; }\n"},
         {"lib/use.c", "int run(void) { return helper(); }\n"}});
    EXPECT_EQ(still_written("diff --git a/till/a.go b/till/b.go\n" + kMoved +
                            "till/a.go\nrename to till/b.go\n--- a/till/a.go\n+++ b/till/b.go\n"
                            "@@ -7 +7 @@\n-func Alpha() int { return 0 }\n"
                            "+func Alpha() int { return 1 }\n"
                            "diff --git a/src/A.kt b/src/B.kt\n" +
                            kMoved +
                            "src/A.kt\nrename to src/B.kt\n--- a/src/A.kt\n+++ b/src/B.kt\n"
                            "@@ -4 +4 @@\n-fun beta(): Int { return 0 }\n"
                            "+fun beta(): Int { return 1 }\n"
                            "diff --git a/lib/a.c b/lib/b.c\n" +
                            kMoved +
                            "lib/a.c\nrename to lib/b.c\n--- a/lib/a.c\n+++ b/lib/b.c\n"
                            "@@ -2 +2 @@\n-int two(void) { return 1; }\n"
                            "+int two(void) { return 2; }\n"),
              Paths{});
}

// Who imports it by the old name breaks, whatever else was done to the file. One that it lost on
// the way is gone for who names it by the new one, and for the file itself, as well.
TEST_F(CliGone, OfAMovedFileWhoNamesItIsToldWhereItIsNow) {
    index({{"app/__init__.py", ""},
           {"app/desk.py", "import os\n\n\ndef alpha():\n    return beta()\n\n\nclass Till:\n"
                           "    def open(self):\n        return 1\n"},
           {"tests/test_a.py", "from app.till import alpha\n\n\ndef test_a(row):\n    alpha()\n"
                               "    row.open()\n"},
           {"tests/test_b.py", "from app.desk import beta\n\n\ndef test_b():\n    beta()\n"}});
    const std::string diff = "diff --git a/app/till.py b/app/desk.py\n" + kMoved +
                             "app/till.py\nrename to app/desk.py\n--- a/app/till.py\n"
                             "+++ b/app/desk.py\n@@ -1,5 +1,4 @@\n-def beta():\n-    return 0\n"
                             "+import os\n \n \n def alpha():\n";
    EXPECT_EQ(still_written(diff),
              (Paths{"beta app/desk.py:5", "beta tests/test_b.py:1", "beta tests/test_b.py:5",
                     "alpha tests/test_a.py:1", "alpha tests/test_a.py:5"}));
    const auto told = run({"impact", "--diff", "-"}, diff);
    EXPECT_NE(told.out.find("  gone: function alpha (app/till.py:5 before the diff, in app/desk.py "
                            "now), still written at tests/test_a.py:1, 5\n"),
              std::string::npos)
        << told.out;
}

// Whoever has a Till wrote `Till` to get it, so the tests that reach the class were taken for all
// there are. `impact` named one that calls the method on what nobody knows, and `affected` did not.
TEST_F(CliGone, AMethodThatWentIsLookedForBesideItsClass) {
    index({{"app/__init__.py", ""},
           {"app/till.py", "class Till:\n    def shut(self):\n        return 1\n"},
           {"app/make.py", "from app.till import Till\n\n\ndef make():\n    return Till()\n"},
           {"tests/test_make.py",
            "from app.make import make\n\n\ndef test_m():\n    assert make().shut()\n"},
           {"tests/test_row.py", "def test_t(row):\n    assert row.open()\n"},
           {"tests/test_none.py", "def test_z():\n    assert 1\n"}});
    const std::string diff = "--- a/app/till.py\n+++ b/app/till.py\n@@ -1,5 +1,3 @@\n class Till:\n"
                             "-    def open(self):\n-        return 1\n     def shut(self):\n"
                             "         return 1\n";
    EXPECT_EQ(still_written(diff), Paths{"Till.open tests/test_row.py:2"});
    EXPECT_EQ(affected(diff), (Paths{"tests/test_make.py", "tests/test_row.py"}));
}

// `outer` is one hop from the name that went, and none from what changed in it: its test, a hop
// further, was past the depth.
TEST_F(CliGone, WhoHoldsWhatChangedIsAsNearAsItIsWhateverElseLeadsThere) {
    index({{"app/__init__.py", ""},
           {"app/till.py", kPython},
           {"app/desk.py", "from app.till import delta\n\n\ndef outer():\n    delta(1)\n\n"
                           "    def inner():\n        return 2\n\n    return 5\n"},
           {"tests/test_outer.py",
            "from app.desk import outer\n\n\ndef test_o():\n    assert outer()\n"},
           {"tests/test_none.py", "def test_z():\n    assert 1\n"}});
    const std::string diff = kPythonDiff + "--- a/app/desk.py\n+++ b/app/desk.py\n@@ -7,2 +7,2 @@\n"
                                           "     def inner():\n-        return 1\n"
                                           "+        return 2\n";
    EXPECT_EQ(run({"affected", "--depth", "1", "--diff", "-"}, diff).out, "tests/test_outer.py\n");
}

} // namespace
} // namespace ulsp::test
