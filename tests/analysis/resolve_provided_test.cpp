// pytest's fixtures: which function a test's parameter means, and the type it has.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

using Files = std::map<std::string, std::string>;
using Found = std::set<std::string>;

/// What uses `to` ("path:name"), by a certain edge, and with "?" by a guess.
Found users(const CodeGraph& g, const std::string& to) {
    Found out;
    for (const auto& e : g.dump_edges()) {
        if (e.ends_with("-> " + to) && e.find(" -contains[") == std::string::npos &&
            e.find(" -imports[") == std::string::npos && e.find(" -tests[") == std::string::npos) {
            out.insert(e.substr(0, e.find(" -")) +
                       (e.find("[resolved]") == std::string::npos ? "?" : ""));
        }
    }
    return out;
}

Found users(const Files& files, const std::string& to) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return users(g, to);
}

const std::string kFixture = "import pytest\nfrom shop import Store\n\n\n@pytest.fixture\n"
                             "def store():\n    return Store()\n";
const std::string kTest = "def test_total(store):\n    store.save(1)\n";
const std::string kShop = "class Store:\n    def save(self, row):\n        return row\n\n\n"
                          "class Other:\n    def save(self, row): ...\n";

TEST(PytestFixtures, AParameterOfATestTakesTheOneOfItsName) {
    EXPECT_EQ(users({{"test_a.py", kFixture + "\n\n" + kTest}}, "test_a.py:store"),
              Found{"test_a.py:test_total"});
    // In a class of tests, and of its own.
    EXPECT_EQ(users({{"test_a.py", kFixture + "\n\nclass TestStore:\n"
                                              "    def test_total(self, store): ...\n"}},
                    "test_a.py:store"),
              Found{"test_a.py:TestStore.test_total"});
    EXPECT_EQ(users({{"test_a.py", kFixture + "\n\nclass TestStore:\n    @pytest.fixture\n"
                                              "    def store(self): ...\n\n"
                                              "    def test_total(self, store): ...\n"}},
                    "test_a.py:TestStore.store"),
              Found{"test_a.py:TestStore.test_total"});
}

TEST(PytestFixtures, TheNearestConftestAboveHandsIt) {
    const Files files{{"tests/conftest.py", kFixture},
                      {"tests/unit/conftest.py", kFixture},
                      {"tests/unit/deep/test_a.py", kTest},
                      {"tests/test_b.py", kTest},
                      {"other/test_c.py", kTest}};
    EXPECT_EQ(users(files, "tests/unit/conftest.py:store"),
              Found{"tests/unit/deep/test_a.py:test_total"});
    EXPECT_EQ(users(files, "tests/conftest.py:store"), Found{"tests/test_b.py:test_total"});
}

TEST(PytestFixtures, AFixtureTakesOthersAndTheOneItReplaces) {
    EXPECT_EQ(users({{"tests/conftest.py", kFixture},
                     {"tests/unit/conftest.py", "import pytest\n\n\n@pytest.fixture\n"
                                                "def store(store):\n    return store\n\n\n"
                                                "@pytest.fixture()\ndef ready(store): ...\n"}},
                    "tests/conftest.py:store"),
              Found{"tests/unit/conftest.py:store"});
    EXPECT_EQ(users({{"tests/conftest.py", kFixture + "\n\n@pytest.fixture()\n"
                                                      "def ready(store): ...\n"}},
                    "tests/conftest.py:store"),
              Found{"tests/conftest.py:ready"});
}

// Which of the two is there, a condition says that nobody reads.
TEST(PytestFixtures, TwoOfOneNameInAFileAreBothCandidates) {
    const Files files{{"shop.py", kShop},
                      {"conftest.py", "import sys\nimport pytest\nfrom shop import Other, Store\n\n"
                                      "if sys.platform == \"win32\":\n    @pytest.fixture\n"
                                      "    def store() -> Store: ...\nelse:\n    @pytest.fixture\n"
                                      "    def store() -> Other: ...\n"},
                      {"test_a.py", kTest}};
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto edges = test::reference_edges(g);
    const std::string one = "test_a.py:test_total -calls_candidate[heuristic of 2]-> "
                            "conftest.py:store\n";
    const auto first = edges.find(one);
    ASSERT_NE(first, std::string::npos) << edges;
    EXPECT_NE(edges.find(one, first + 1), std::string::npos) << edges;
    EXPECT_EQ(users(g, "shop.py:Store.save"), Found{"test_a.py:test_total?"});
}

TEST(PytestFixtures, OneThatTakesItsOwnNameMeansNoneOfItsFile) {
    const Files files{{"tests/conftest.py", kFixture},
                      {"tests/unit/conftest.py",
                       kFixture + "\n\n@pytest.fixture\ndef store(store):\n    return store\n"}};
    EXPECT_EQ(users(files, "tests/conftest.py:store"), Found{"tests/unit/conftest.py:store"});
    EXPECT_EQ(users(files, "tests/unit/conftest.py:store"), Found{});
}

TEST(PytestFixtures, AnImportedOneIsTheModules) {
    EXPECT_EQ(users({{"shop/fixtures.py", kFixture},
                     {"tests/conftest.py", "from shop.fixtures import store\n"},
                     {"tests/test_a.py", kTest},
                     {"apart/test_b.py", "from shop.fixtures import store\n" + kTest}},
                    "shop/fixtures.py:store"),
              (Found{"tests/test_a.py:test_total", "apart/test_b.py:test_total"}));
    EXPECT_EQ(users({{"shop/fixtures.py", kFixture},
                     {"tests/conftest.py", "from shop.fixtures import *\n"},
                     {"tests/test_a.py", kTest}},
                    "shop/fixtures.py:store"),
              Found{"tests/test_a.py:test_total"});
}

// A plugin's is loaded by a setting, which is not read: a guess, and no proof of absence.
TEST(PytestFixtures, OneThatNothingHereImportsIsAGuess) {
    const Files files{{"shop/fixtures.py", kFixture},
                      {"tests/test_a.py", kTest},
                      {"tests/test_b.py", kFixture + "\n\n" + kTest}};
    EXPECT_EQ(users(files, "shop/fixtures.py:store"), Found{"tests/test_a.py:test_total?"});
    EXPECT_EQ(users(files, "tests/test_b.py:store"), Found{"tests/test_b.py:test_total"});
}

TEST(PytestFixtures, AGivenNameAStringAndADefault) {
    const std::string given = "import pytest\n\n\n@pytest.fixture(name=\"store\")\n"
                              "def make_store(): ...\n";
    EXPECT_EQ(users({{"conftest.py", given}, {"test_a.py", kTest}}, "conftest.py:make_store"),
              Found{"test_a.py:test_total"});
    EXPECT_EQ(users({{"conftest.py", given}, {"test_a.py", "def test_total(make_store): ...\n"}},
                    "conftest.py:make_store"),
              Found{});
    EXPECT_EQ(users({{"conftest.py", kFixture},
                     {"test_a.py", "import pytest\n\n\n@pytest.mark.usefixtures(\"store\")\n"
                                   "def test_one(): ...\n\n\n"
                                   "@pytest.mark.usefixtures(\"store\")\nclass TestTwo:\n"
                                   "    def test_two(self): ...\n\n\n"
                                   "def test_three(request):\n"
                                   "    request.getfixturevalue(\"store\")\n\n\n"
                                   "def test_four(store=None): ...\n\n\n"
                                   "def helper(store): ...\n"}},
                    "conftest.py:store"),
              (Found{"test_a.py:test_one", "test_a.py:TestTwo", "test_a.py:test_three"}));
}

TEST(PytestFixtures, AGivenNameIsImportedAndInheritedByTheFunctionsOwn) {
    const std::string given = "import pytest\n\n\n@pytest.fixture(name=\"store\")\n"
                              "def make_store(): ...\n";
    EXPECT_EQ(users({{"shop/fixtures.py", given},
                     {"tests/conftest.py", "from shop.fixtures import make_store\n"},
                     {"tests/test_a.py", kTest}},
                    "shop/fixtures.py:make_store"),
              Found{"tests/test_a.py:test_total"});
    EXPECT_EQ(users({{"test_a.py", "import pytest\n\n\nclass Base:\n"
                                   "    @pytest.fixture(name=\"store\")\n"
                                   "    def make_store(self): ...\n\n\nclass TestTotal(Base):\n"
                                   "    def test_total(self, store): ...\n"}},
                    "test_a.py:Base.make_store"),
              Found{"test_a.py:TestTotal.test_total"});
}

TEST(PytestFixtures, WhatParametrizeHandsIsNoFixture) {
    EXPECT_EQ(users({{"conftest.py", kFixture},
                     {"test_a.py", "import pytest\n\n\n"
                                   "@pytest.mark.parametrize(\"cash, store\", [(1, 2)])\n"
                                   "def test_one(cash, store): ...\n\n\n"
                                   "@pytest.mark.parametrize([\"store\"], [(1,)])\n"
                                   "def test_two(store): ...\n\n\n"
                                   "@pytest.mark.parametrize(\"store\", [1], indirect=True)\n"
                                   "def test_three(store): ...\n"}},
                    "conftest.py:store"),
              Found{"test_a.py:test_three"});
}

// A mark on a class, or in the `pytestmark` of a class or a file, is on each test in it.
TEST(PytestFixtures, WhatIsHandedToAClassOrAFileIsNoFixture) {
    const auto users_in = [](const std::string& tests) {
        return users({{"conftest.py", kFixture}, {"test_a.py", "import pytest\n\n\n" + tests}},
                     "conftest.py:store");
    };
    const std::string beside = "\n\nclass TestTwo:\n    def test_two(self, store): ...\n";
    const Found other{"test_a.py:TestTwo.test_two"};
    EXPECT_EQ(users_in("@pytest.mark.parametrize(\"store\", [1])\nclass TestOne:\n"
                       "    @pytest.mark.slow\n    def test_one(self, store): ...\n" +
                       beside),
              other);
    EXPECT_EQ(
        users_in("class TestOne:\n    pytestmark = pytest.mark.parametrize(\"store\", [1])\n\n"
                 "    def test_one(self, store): ...\n" +
                 beside),
        other);
    EXPECT_EQ(users_in("@pytest.mark.parametrize(argvalues=[1], argnames=\"store\")\n"
                       "def test_one(store): ...\n" +
                       beside),
              other);
    for (const std::string mark :
         {"pytest.mark.parametrize(\"store\", [1])",
          "[pytest.mark.slow, pytest.mark.parametrize(argnames=[\"store\"], argvalues=[(1,)])]"}) {
        EXPECT_EQ(users_in("pytestmark = " + mark + "\n" + beside), Found{}) << mark;
    }
    // Another name, another mark, and one that is a fixture's parameter.
    for (const std::string mark :
         {"pytest.mark.parametrize(\"cash\", [1])", "pytest.mark.usefixtures(\"cash\")",
          "pytest.mark.parametrize(\"store\", [1], indirect=True)"}) {
        EXPECT_EQ(users_in("pytestmark = " + mark + "\n" + beside), other) << mark;
    }
}

TEST(PytestFixtures, OneForEveryTestIsRunByEachFileOfThem) {
    const std::string all = "import pytest\n\n\n@pytest.fixture(autouse=True)\n"
                            "def clean(): ...\n";
    EXPECT_EQ(users({{"tests/conftest.py", all},
                     {"tests/test_a.py", "def test_one(): ...\n"},
                     {"tests/deep/test_b.py", "def test_two(): ...\n"},
                     {"tests/helper.py", "def help(): ...\n"},
                     {"test_c.py", "def test_three(): ...\n"}},
                    "tests/conftest.py:clean"),
              (Found{"tests/test_a.py", "tests/deep/test_b.py"}));
    // Through an import too, of the file that hands it on or of the tests' own.
    EXPECT_EQ(users({{"shop/fixtures.py", all},
                     {"tests/conftest.py", "from shop.fixtures import clean\n"},
                     {"tests/test_a.py", "def test_one(): ...\n"},
                     {"apart/test_b.py", "from shop.fixtures import *\n\n\ndef test_two(): ...\n"},
                     {"apart/test_c.py", "def test_three(): ...\n"}},
                    "shop/fixtures.py:clean"),
              (Found{"tests/test_a.py", "apart/test_b.py"}));
}

// How a directory, a file or a class switches one off: by another of its name, which need not say
// that it is for every test.
TEST(PytestFixtures, TheNearestOfThoseForEveryTestIsRun) {
    const std::string all = "import pytest\n\n\n@pytest.fixture(autouse=True)\n"
                            "def clean(): ...\n";
    const std::string plain = "import pytest\n\n\n@pytest.fixture\ndef clean(): ...\n";
    const std::string test = "\n\ndef test_one(): ...\n";
    for (const auto& nearer : {all, plain}) {
        const Files files{{"tests/conftest.py", all},
                          {"tests/unit/conftest.py", nearer},
                          {"tests/unit/test_a.py", test},
                          {"tests/test_b.py", test},
                          {"tests/test_c.py", nearer + test}};
        EXPECT_EQ(users(files, "tests/conftest.py:clean"), Found{"tests/test_b.py"}) << nearer;
        EXPECT_EQ(users(files, "tests/unit/conftest.py:clean"), Found{"tests/unit/test_a.py"});
        EXPECT_EQ(users(files, "tests/test_c.py:clean"), Found{"tests/test_c.py"});
    }
    const Files files{{"tests/conftest.py", all},
                      {"tests/test_a.py", "import pytest\n\n\nclass TestOne:\n    @pytest.fixture\n"
                                          "    def clean(self): ...\n\n"
                                          "    def test_one(self): ...\n" +
                                              test}};
    EXPECT_EQ(users(files, "tests/conftest.py:clean"), Found{"tests/test_a.py"});
    EXPECT_EQ(users(files, "tests/test_a.py:TestOne.clean"), Found{"tests/test_a.py:TestOne"});
}

TEST(PytestFixtures, TwoForEveryTestInOneFileAreBothCandidates) {
    const std::string one = "    @pytest.fixture(autouse=True)\n    def clean(): ...\n";
    EXPECT_EQ(
        users({{"conftest.py", "import sys\nimport pytest\n\nif sys.platform == \"win32\":\n" +
                                   one + "else:\n" + one},
               {"test_a.py", "def test_one(): ...\n"}},
              "conftest.py:clean"),
        Found{"test_a.py?"});
}

TEST(PytestFixtures, AParameterHasTheTypeOfWhatItsFixtureGives) {
    const auto with = [](const std::string& fixture, const std::string& body) {
        return users({{"shop.py", kShop},
                      {"conftest.py", "import pytest\nfrom shop import Store\n"
                                      "from typing import Iterator\n\n\n" +
                                          fixture},
                      {"test_a.py", "def test_total(store):\n" + body}},
                     "shop.py:Store.save");
    };
    const std::string saves = "    store.save(1)\n";
    const Found sure{"test_a.py:test_total"};
    EXPECT_EQ(with("@pytest.fixture\ndef store() -> Store:\n    return make()\n", saves), sure);
    EXPECT_EQ(with("@pytest.fixture\ndef store():\n    return Store()\n", saves), sure);
    EXPECT_EQ(with("@pytest.fixture\ndef store() -> Iterator[Store]:\n    yield make()\n", saves),
              sure);
    EXPECT_EQ(with("@pytest.fixture\ndef store():\n    s = Store()\n    yield s\n", saves), sure);
    EXPECT_EQ(with("@pytest.fixture\nasync def store() -> Store:\n    return make()\n", saves),
              sure);
    EXPECT_EQ(with("@pytest.fixture\ndef store() -> Store: ...\n",
                   "    other = store\n    other.save(1)\n"),
              sure);
    // What is not told stays a guess, and a name given again is another value's.
    EXPECT_EQ(with("@pytest.fixture\ndef store():\n    return make()\n", saves),
              Found{"test_a.py:test_total?"});
    EXPECT_EQ(with("@pytest.fixture\ndef store():\n    yield from make()\n", saves),
              Found{"test_a.py:test_total?"});
    EXPECT_EQ(with("@pytest.fixture\ndef store() -> Store: ...\n",
                   "    store = make(store)\n    store.save(1)\n"),
              Found{"test_a.py:test_total?"});
}

TEST(PytestFixtures, ANearerFileThatOnlyImportsIsTakenWhenItComes) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"tests/conftest.py", kFixture},
                   {"tests/given.py", kFixture},
                   {"tests/unit/test_a.py", kTest}});
    const Found uses{"tests/unit/test_a.py:test_total"};
    EXPECT_EQ(users(g, "tests/conftest.py:store"), uses);
    test::feed(g, "tests/unit/conftest.py", "from tests.given import store\n");
    g.settle();
    EXPECT_EQ(users(g, "tests/given.py:store"), uses);
    EXPECT_EQ(users(g, "tests/conftest.py:store"), Found{});
    g.remove("tests/unit/conftest.py");
    g.settle();
    EXPECT_EQ(users(g, "tests/conftest.py:store"), uses);
}

TEST(PytestFixtures, ANearerOneIsTakenWhenItIsSaved) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"tests/conftest.py", kFixture}, {"tests/unit/test_a.py", kTest}});
    const Found uses{"tests/unit/test_a.py:test_total"};
    EXPECT_EQ(users(g, "tests/conftest.py:store"), uses);
    test::feed(g, "tests/unit/conftest.py", "import pytest\n\n\ndef store(): ...\n");
    g.settle();
    EXPECT_EQ(users(g, "tests/conftest.py:store"), uses) << "a function under no decorator";
    test::feed(g, "tests/unit/conftest.py", kFixture);
    g.settle();
    EXPECT_EQ(users(g, "tests/unit/conftest.py:store"), uses);
    EXPECT_EQ(users(g, "tests/conftest.py:store"), Found{});
    test::feed(g, "tests/unit/conftest.py", "from tests.given import store\n");
    test::feed(g, "tests/given.py", kFixture);
    g.settle();
    EXPECT_EQ(users(g, "tests/given.py:store"), uses);
    test::feed(g, "tests/unit/conftest.py",
               "import pytest\n\n\n@pytest.fixture(name=\"store\")\ndef other(): ...\n");
    g.settle();
    EXPECT_EQ(users(g, "tests/unit/conftest.py:other"), uses);
    g.remove("tests/unit/conftest.py");
    g.settle();
    EXPECT_EQ(users(g, "tests/conftest.py:store"), uses);
}

// Nothing in the tests names one that is for every test: who asks again is told by the file that
// hands it on.
TEST(PytestFixtures, OneForEveryTestComesAndGoesWithAnImport) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"shop/fixtures.py", "import pytest\n\n\n@pytest.fixture(autouse=True)\n"
                                        "def clean(): ...\n"},
                   {"tests/conftest.py", "import pytest\n"},
                   {"tests/unit/test_a.py", "def test_one(): ...\n"},
                   {"apart/test_b.py", "def test_two(): ...\n"}});
    EXPECT_EQ(users(g, "shop/fixtures.py:clean"), Found{});
    for (const auto* import :
         {"from shop.fixtures import clean\n", "from shop.fixtures import *\n"}) {
        test::feed(g, "tests/conftest.py", import);
        g.settle();
        EXPECT_EQ(users(g, "shop/fixtures.py:clean"), Found{"tests/unit/test_a.py"}) << import;
        test::feed(g, "tests/conftest.py", "import pytest\n");
        g.settle();
        EXPECT_EQ(users(g, "shop/fixtures.py:clean"), Found{}) << import;
    }
}

} // namespace
