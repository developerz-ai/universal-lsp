// The same as crowded_names_test.cpp for Python, where the rule holds of what is in a class alone:
// `__init__`, or the `name` of a model. No import names the module of `pkg.mod.name`.
#include "one_save.hpp"
#include "random_saves.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace ulsp::analysis;

/// More definitions of each of the names the files below have too than are looked through.
std::string crowd() {
    std::string out = "crowded = True\n";
    for (int i = 0; i < 130; ++i) {
        out += "\n\nclass Crowd" + std::to_string(i) +
               ":\n    name = ''\n    held = 0\n\n    def __init__(self): ...\n\n"
               "    def run(self): ...\n\n    def get(self): ...\n\n    def client(self): ...\n";
    }
    return out;
}

/// `files` beside the crowd.
test::Project among(test::Project files) {
    files.emplace("crowd/a.py", crowd());
    return files;
}

const std::string kItem = "class Item:\n    def run(self): ...\n";
const std::string kMore = kItem + "\n    def get(self): ...\n";

// A row for each way an edit of a crowded member reaches a file that does not write it.
const std::vector<test::Save> kReached{
    {"ByTheClassItIsIn",
     among({{"app/item.py", kItem}, {"app/use.py", "from app.item import Item\n\nItem().get()\n"}}),
     {{"app/item.py", kMore}}},
    {"ByAnotherNameOfTheClass",
     among({{"app/item.py", kItem},
            {"app/use.py", "from app.item import Item as Thing\n\nThing().get()\n"}}),
     {{"app/item.py", kMore}}},
    {"ByTheClassOfAModule",
     among({{"app/item.py", kItem},
            {"app/use.py", "import app.item\n\n\ndef f(x: app.item.Item):\n    x.get()\n"}}),
     {{"app/item.py", kMore}}},
    {"ByAPackageThatHandsAllOn",
     among({{"app/item.py", kItem},
            {"app/__init__.py", "from .item import *\n"},
            {"use.py", "import app\n\napp.Item().get()\n"}}),
     {{"app/item.py", kMore}}},
    {"ThroughWhatAnotherReturns",
     among({{"app/item.py", kItem},
            {"app/give.py", "from app.item import Item\n\n\ndef give() -> Item:\n"
                            "    return Item()\n"},
            {"app/use.py", "from app.give import give\n\ngive().get()\n"}}),
     {{"app/item.py", kMore}}},
    {"ThroughAFieldOfAThird",
     among({{"app/item.py", kItem},
            {"app/store.py", "from app.item import Item\n\n\nclass Store:\n    kept: Item\n"},
            {"app/use.py", "from app.store import Store\n\nStore().kept.get()\n"}}),
     {{"app/item.py", kMore}}},
    {"ByAClassBelow",
     among({{"app/item.py", kItem},
            {"app/sub.py", "from app.item import Item as Base\n\n\nclass Sub(Base):\n"
                           "    def go(self):\n        self.get()\n"},
            {"app/use.py", "from app.sub import Sub\n\nSub().get()\n"}}),
     {{"app/item.py", kMore}}},
    {"AsWhatAMethodOverrides",
     among({{"app/item.py", kItem},
            {"app/sub.py", "from app.item import Item\n\n\nclass Sub(Item):\n"
                           "    def get(self): ...\n"}}),
     {{"app/item.py", kMore}}},
    {"AsTheConstructorOfAClassBelow",
     among({{"app/item.py", kItem},
            {"app/sub.py", "from app.item import Item\n\n\nclass Sub(Item):\n"
                           "    def __init__(self):\n        super().__init__()\n"}}),
     {{"app/item.py", kItem + "\n    def __init__(self): ...\n"}}},
    // The mixin names neither the class it goes before nor the one that has both.
    {"AsWhatComesAfterAMixin",
     among({{"app/item.py", kItem},
            {"app/mixin.py", "class Mixin:\n    def get(self):\n        super().get()\n"},
            {"app/both.py", "from app.item import Item\nfrom app.mixin import Mixin\n\n\n"
                            "class Both(Mixin, Item): ...\n"}}),
     {{"app/item.py", kMore}}},
    // `self.held` is an Item for as long as no class it may be gives it another one.
    {"AsWhatAClassBelowGives",
     among({{"app/item.py", kItem},
            {"app/box.py", "from app.item import Item\n\n\nclass Box:\n"
                           "    def __init__(self):\n        self.held = Item()\n\n"
                           "    def go(self):\n        self.held.run()\n"},
            {"app/sub.py", "from app.box import Box\n\n\nclass Sub(Box): ...\n"}}),
     {{"app/sub.py", "from app.box import Box\n\n\nclass Sub(Box):\n    held = None\n"}}},
    // A framework hands it on by its name alone.
    {"AsAFixtureOfAClass",
     among({{"tests/base.py", "class Base: ...\n"},
            {"tests/test_use.py", "from tests.base import Base\n\n\nclass TestUse(Base):\n"
                                  "    def test_it(self, client): ...\n"}}),
     {{"tests/base.py", "import pytest\n\n\nclass Base:\n    @pytest.fixture\n"
                        "    def client(self): ...\n"}}},
    {"AsAFixtureByAnotherName",
     among({{"tests/base.py", "class Base: ...\n"},
            {"tests/test_use.py", "from tests.base import Base\n\n\nclass TestUse(Base):\n"
                                  "    def test_it(self, given): ...\n"}}),
     {{"tests/base.py", "import pytest\n\n\nclass Base:\n    @pytest.fixture(name=\"given\")\n"
                        "    def client(self): ...\n"}}},
    // Of a module: whoever asked for the name, crowded or not.
    {"AsAFunctionOfAModuleNoImportNames",
     among({{"app/__init__.py", ""},
            {"app/item.py", kItem},
            {"use.py", "import app\nimport app.item\n\napp.item.get()\n"}}),
     {{"app/item.py", kItem + "\n\ndef get(): ...\n"}}},
    {"ByNameAloneWhenItIsRare",
     among({{"app/use.py", "def f(p):\n    p.rare()\n"}}),
     {{"app/new.py", "class Rare:\n    def rare(self): ...\n"}}},
};

class CrowdedMembersReached : public testing::TestWithParam<test::Save> {};

TEST_P(CrowdedMembersReached, LeavesWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(CrowdedMembersReached, LeavesWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

INSTANTIATE_TEST_SUITE_P(Saves, CrowdedMembersReached, testing::ValuesIn(kReached),
                         [](const auto& save) { return save.param.name; });

// Of a class without a name (`?`) a member of any class may be the member: news to more than those
// that asked for its class. Python has none, but one that is being typed.
TEST(ClassWithoutAName, NoTypeOfAPythonFileRestsOnIt) {
    const std::string body = ":\n    def __init__(self):\n        self.held = Item()\n\n"
                             "    def go(self):\n        at = self.held\n        at.run()\n"
                             "        return at\n";
    for (const std::string head :
         {"class ", "class", "class (Item)", "x = class", "@dec\nclass "}) {
        const auto facts = test::extract("python", kItem + "\n\n" + head + body);
        for (const auto* hints : {&facts.refs.receiver_type, &facts.defs.type}) {
            for (const auto hint : *hints) {
                EXPECT_FALSE(facts.str(hint).starts_with("held:?")) << head;
            }
        }
    }
}

/// Every way there is to a member, each to one of a crowded name.
test::Project project() {
    return {
        {"crowd/a.py", crowd()},
        {"crowd/b.py", "class Few:\n    name = ''\n\n    def run(self): ...\n\n"
                       "    def get(self): ...\n"},
        {"app/__init__.py", "from . import item\nfrom .store import Store as Shop\n"},
        {"app/item.py", "class Item:\n    name = 'a'\n\n    def __init__(self, name=''):\n"
                        "        self.name = name\n\n    def run(self) -> 'Item':\n"
                        "        return self\n\n\ndef run(): ...\n\n\nheld = Item()\n"},
        {"app/other.py", "class Item:\n    def get(self): ...\n\n    def run(self): ...\n\n\n"
                         "def get() -> Item:\n    return Item()\n"},
        {"app/store.py", "from app.item import Item\n\n\nclass Store:\n    def __init__(self):\n"
                         "        self.held = Item()\n\n    def get(self) -> Item:\n"
                         "        return self.held\n\n    def run(self):\n"
                         "        self.held.run()\n        self.get().name\n"},
        {"app/sub.py", "from app.item import Item as Base\nfrom app.store import Store\n\n\n"
                       "class Sub(Base):\n    def run(self):\n        super().run()\n"
                       "        self.name\n\n\nclass Far(Store):\n    held = None\n\n"
                       "    def go(self):\n        self.held.run()\n        self.get().run()\n"},
        {"app/mixin.py", "class Mixin:\n    def run(self):\n        super().run()\n\n"
                         "    def get(self):\n        return super().get()\n"},
        {"app/both.py", "from app.mixin import Mixin\nfrom app.store import Store\n\n\n"
                        "class Both(Mixin, Store):\n    def __init__(self):\n"
                        "        super().__init__()\n\n\nBoth().run()\nBoth().get().name\n"},
        {"use.py", "import app\nimport app.other\nfrom app import Shop\n\nShop().get().run()\n"
                   "app.item.Item(name='b').name\napp.item.run()\napp.item.held.run()\n"
                   "app.other.get().get()\napp.other.Item().run()\n"},
        {"chain.py", "def f(p):\n    p.run()\n    p.item.name\n    p.held.get()\n    p.name\n"},
        {"writes.py", "def h(b, c):\n    b.name = 1\n    c.held = 2\n"},
        {"tests/conftest.py", "import pytest\nfrom app.store import Store\n\n\n@pytest.fixture\n"
                              "def client():\n    return Store()\n\n\nclass Base:\n"
                              "    @pytest.fixture\n    def get(self): ...\n"},
        {"tests/test_use.py", "from tests.conftest import Base\n\n\nclass TestUse(Base):\n"
                              "    name = 'c'\n\n    def test_run(self, client, get):\n"
                              "        client.run()\n        self.name\n\n    def run(self):\n"
                              "        class Item:\n            name = 'd'\n\n"
                              "            def get(self): ...\n\n        Item().get()\n"},
    };
}

using SeedStart = std::tuple<std::uint32_t, std::string>;

class CrowdedMembers : public testing::TestWithParam<SeedStart> {};

TEST_P(CrowdedMembers, LeaveWhatAFreshGraphSays) {
    const auto& [seed, start] = GetParam();
    test::RandomSaves saves(project(), seed,
                            start == "restored" ? test::Start::restored : test::Start::extracted);
    for (int edit = 0; edit < 30; ++edit) {
        ASSERT_EQ(saves.step(edit % 4 == 3 ? 3 : 1), "") << "seed " << seed << ", edit " << edit;
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, CrowdedMembers,
                         testing::Combine(testing::Values(1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U,
                                                          11U, 12U),
                                          testing::Values("extracted", "restored")),
                         [](const auto& run) {
                             return "seed" + std::to_string(std::get<0>(run.param)) + "_" +
                                    std::get<1>(run.param);
                         });

/// The files that resolve again when `path` becomes `text`.
std::set<std::string> resolved_for(const std::string& path, const std::string& text) {
    graph::CodeGraph graph(parse::LanguageRegistry::builtin());
    test::ExtractedFiles extracted;
    test::load(graph, project(), extracted);
    test::feed(graph, path, text, extracted);
    std::set<std::string> out;
    for (const auto file : graph.settle()) {
        out.emplace(graph.resolver().path(file));
    }
    return out;
}

using Paths = std::set<std::string>;

TEST(CrowdedMembersCost, ANewClassWithANameIsNewsToNobody) {
    EXPECT_EQ(resolved_for("app/row.py", "class Row:\n    name = 'r'\n\n"
                                         "    def __init__(self): ...\n\n    def get(self): ...\n"),
              (Paths{"app/row.py"}));
}

TEST(CrowdedMembersCost, AMemberIsNewsToThoseWhoAskedForItsClass) {
    EXPECT_EQ(resolved_for("crowd/b.py", "class Few:\n    def run(self): ...\n"),
              (Paths{"crowd/b.py"}));
    // Of an `Item` it is news to whoever asked for one, whichever they meant.
    const auto again = resolved_for("app/other.py", "class Item:\n    def run(self): ...\n\n\n"
                                                    "def get() -> Item:\n    return Item()\n");
    EXPECT_TRUE(again.contains("use.py"));
    EXPECT_FALSE(again.contains("chain.py"));
    EXPECT_FALSE(again.contains("app/mixin.py"));
}

} // namespace
