// A diff that renames or deletes a definition breaks who still calls it, for sure. The index has
// the text after the diff, where nothing of that definition is left, so whoever starts at what the
// index has lists none of them.
#include "cli_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;
using Files = std::vector<std::pair<std::string, std::string>>;
using Paths = std::vector<std::string>;

class CliGone : public CliFixture {
protected:
    /// An index of `files`, which are the workspace after the diff.
    void index(const Files& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        const auto r = run({"init"});
        ASSERT_EQ(r.exit, Exit::ok) << r.err;
    }

    /// The tests to run for `diff`.
    Paths affected(const std::string& diff) {
        const auto r = run({"affected", "--diff", "-"}, diff);
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        Paths out;
        std::istringstream lines(r.out);
        for (std::string line; std::getline(lines, line);) {
            out.push_back(line);
        }
        return out;
    }

    /// `path:line` of all that `impact` says still writes what `diff` takes away, after the name of
    /// that: `delta tests/test_delta.py:1`.
    Paths still_written(const std::string& diff) {
        const auto r = run({"impact", "--diff", "-", "--json"}, diff);
        const auto json = r.json();
        const auto gone = json.root().require("data").field("gone");
        Paths out;
        if (!gone.present()) {
            ADD_FAILURE() << r.out;
            return out;
        }
        for (const auto& each : gone.elements()) {
            for (const auto& use : each.require("uses").elements()) {
                out.push_back(std::string(each.require("name").as_string()) + " " +
                              std::string(use.require("path").as_string()) + ":" +
                              std::to_string(use.require("line").as_int()));
            }
        }
        return out;
    }
};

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

} // namespace
} // namespace ulsp::test
