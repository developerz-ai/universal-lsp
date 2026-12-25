// What a framework makes of a name: a fixture's members in a test, a fixture that a parameter
// takes, a test by its title, a function that a decorator hands on. A use that no edge shows
// has to be told as one, or a rename leaves it behind.
#include "engine/index/architecture.hpp"
#include "name_uses_fixture.hpp"

namespace ulsp::test {
namespace {

class FrameworkUses : public NameUses {
protected:
    std::set<std::string> along(const std::string& spec) const {
        std::set<std::string> out;
        for (const auto& use : scan(spec).along) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }

    std::vector<std::string> unreferenced() const {
        std::vector<std::string> out;
        const auto& languages = analysis::parse::LanguageRegistry::builtin();
        for (const auto r : indexer::unreferenced(*snap_, languages, {})) {
            out.emplace_back(snap_->symbols().name(r));
        }
        return out;
    }
};

using Places = std::set<std::string>;

const std::string kTill = "#pragma once\nstruct Till {\n    int open_till(int n);\n"
                          "    static void SetUpTestSuite();\n};\n";

TEST_F(FrameworkUses, ATestsBodyUsesWhatItsFixtureHas) {
    load({{"till.hpp", kTill},
          {"till_test.cpp", "#include \"till.hpp\"\nTEST_F(Till, Opens) {\n    open_till(5);\n}\n"
                            "TEST(Bank, Other) {\n    open_till(6);\n}\n"}});
    EXPECT_EQ(listed("Till::open_till"), Places{"till_test.cpp:3"});
    EXPECT_EQ(unexplained("Till::open_till"), Places{}) << "`TEST` has no fixture";
}

// A macro the plugin knows nothing of may put the body into any class.
TEST_F(FrameworkUses, AnUnknownMacrosBodyMayBeTheClasss) {
    load({{"till.hpp", kTill},
          {"till_test.cpp", "#include \"till.hpp\"\nCASE(Till, opens) {\n    open_till(5);\n}\n"
                            "CASE_WITH(\"opens\") {\n    TestFixture::open_till(6);\n}\n"},
          {"other.cpp", "void open_till(int);\nvoid run() {\n    open_till(7);\n}\n"}});
    EXPECT_EQ(listed("Till::open_till"), Places{});
    EXPECT_EQ(unexplained("Till::open_till"), (Places{"till_test.cpp:3", "till_test.cpp:6"}));
}

TEST_F(FrameworkUses, ATestIsFoundByItsTitleAndNamedByNothing) {
    load({{"till.hpp", kTill},
          {"till_test.cpp", "#include \"till.hpp\"\nTEST_F(Till, Opens) {}\n"
                            "TEST(Bank, Opens) {}\nvoid Opens();\n"}});
    EXPECT_EQ(indexer::resolve_symbol(*snap_, "Till.Opens").size(), 1U);
    EXPECT_EQ(indexer::resolve_symbol(*snap_, "TEST").size(), 0U);
    EXPECT_EQ(told("Till.Opens"), Places{});
    EXPECT_EQ(told("Till"), Places{"till_test.cpp:2"}) << "the suite of a fixture is its class";
}

const std::string kStore = "import pytest\n\n\n@pytest.fixture\ndef store():\n    return 1\n";

TEST_F(FrameworkUses, AParameterIsAUseOfTheFixtureItTakes) {
    load({{"tests/conftest.py", kStore},
          {"tests/test_a.py",
           "def test_total(store):\n    store.save(1)\n    keep(store=store)\n\n\n"
           "def helper(store):\n    return store\n"},
          {"apart/test_b.py", "def test_total(store):\n    return store\n"}});
    // The parameter's own uses are renamed with it: where it is passed on, and where it is asked.
    EXPECT_EQ(listed("tests/conftest.py:store"),
              (Places{"tests/test_a.py:1", "tests/test_a.py:3"}));
    EXPECT_EQ(along("tests/conftest.py:store"), Places{"tests/test_a.py:2"});
    // Nothing here says which one it is.
    EXPECT_TRUE(unexplained("tests/conftest.py:store").contains("apart/test_b.py:1"));
    EXPECT_FALSE(unexplained("tests/conftest.py:store").contains("tests/test_a.py:6"));
}

TEST_F(FrameworkUses, AFunctionADecoratorHandsOnIsNotUnreferenced) {
    load({{"shop.py", "import functools\nimport typer\n\napp = typer.Typer()\n\n\n"
                      "@app.command()\ndef total(): ...\n\n\n"
                      "@functools.lru_cache\ndef _kept(): ...\n\n\ndef _left(): ...\n\n\n"
                      "class _Row:\n    @check(\"n\")\n    def _positive(self): ...\n\n"
                      "    @property\n    def _size(self): ...\n\n\n"
                      "@register\nclass _Plugin:\n    def _run(self): ...\n"}});
    auto names = unreferenced();
    std::ranges::sort(names);
    EXPECT_EQ(names, (std::vector<std::string>{"_Row", "_kept", "_left", "_size"}));
}

TEST_F(FrameworkUses, AnAttributeInFrontOfADeclarationIsItsOwn) {
    load({{"src/shop.rs",
           "#[inline]\nfn left() {}\n\n#[no_mangle]\nfn kept() {}\n\nfn after() {}\n"},
          {"Shop.java",
           "class Shop {\n    @Deprecated private void left2() {}\n"
           "    @Scheduled private void kept2() {}\n    private void after2() {}\n}\n"}});
    auto names = unreferenced();
    std::ranges::sort(names);
    EXPECT_EQ(names, (std::vector<std::string>{"Shop", "after", "after2", "left", "left2"}));
}

} // namespace
} // namespace ulsp::test
