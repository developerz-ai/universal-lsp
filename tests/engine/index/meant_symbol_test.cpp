// Which symbol a question about one is about when its name has several
// (indexer::meant_symbol): the program's own, where every other is a test's or a key of a
// data file; and the cases where taking it would answer about the wrong one.
#include "engine/index/queries.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Places = std::vector<std::string>;

class MeantSymbol : public IndexFixture {
protected:
    void SetUp() override {
        fs::remove_all(repo());
        // `drain`: one of the program, two that help tests, one key.
        spit(repo() / "app/pool.py", "def drain():\n    return 1\n");
        spit(repo() / "tests/fakes.py", "def drain():\n    return 2\n");
        spit(repo() / "app/pool_test.py", "class Fake:\n    def drain(self):\n        return 3\n");
        spit(repo() / "deploy/app.yml", "pool:\n  drain: 30\n");
        // `start`: two of the program beside a test's.
        spit(repo() / "app/server.py", "def start():\n    return 1\n");
        spit(repo() / "app/worker.py", "def start():\n    return 2\n");
        spit(repo() / "tests/helpers.py",
             "def start():\n    return 3\n\n\ndef login():\n    return 4\n");
        // `login`: a test's, and a generator's.
        spit(repo() / "app/sdk.generated.py", "def login():\n    return 1\n");
        // `stop`: tests' alone.
        spit(repo() / "tests/a.py", "def stop():\n    return 1\n");
        spit(repo() / "tests/b.py", "def stop():\n    return 2\n");
        // Rust's tests stand in the program's own file, with their helpers.
        spit(repo() / "src/queue.rs",
             "pub struct Queue;\nimpl Queue {\n    pub fn open() -> Queue { Queue }\n}\n\n"
             "#[cfg(test)]\nmod tests {\n    fn open() -> u8 { 1 }\n\n"
             "    #[test]\n    fn works() { open(); }\n}\n");
        // A method of the program that is called as a test is, and its neighbour.
        spit(repo() / "app/client.py",
             "class Client:\n    def test_connection(self):\n        return 1\n\n"
             "    def ping(self):\n        return 2\n");
        spit(repo() / "tests/c.py", "def ping():\n    return 1\n");
        // Two whose hashes begin with the same six digits, #748a58, found by trying names.
        spit(repo() / "m.py", "def f679():\n    return 1\n");
        spit(repo() / "tests/m.py", "def f4118():\n    return 1\n");
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::string place(const std::vector<indexer::Row>& symbol) const {
        const auto v = indexer::view(*snap_, snap_->row_node(symbol.front()));
        return v.path + ":" + std::to_string(v.line);
    }

    /// Where the one meant is; "" when it is for the asker to say.
    std::string meant(const std::string& spec) const {
        const auto found = indexer::meant_symbol(*snap_, spec);
        return found.rows.empty() ? "" : place(found.rows);
    }

    Places others(const std::string& spec) const {
        Places out;
        for (const auto& symbol : indexer::meant_symbol(*snap_, spec).others) {
            out.push_back(place(symbol));
        }
        return out;
    }

    static Places sorted(Places places) {
        std::ranges::sort(places);
        return places;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(MeantSymbol, IsTheProgramsOwnAmongThoseOfTestsAndDataFiles) {
    EXPECT_EQ(meant("drain"), "app/pool.py:1");
    EXPECT_EQ(sorted(others("drain")),
              (Places{"app/pool_test.py:2", "deploy/app.yml:2", "tests/fakes.py:1"}));
}

TEST_F(MeantSymbol, IsNoHelperInAModuleOfTests) {
    EXPECT_EQ(meant("open"), "src/queue.rs:3");
    EXPECT_EQ(others("open"), Places{"src/queue.rs:8"});
}

TEST_F(MeantSymbol, AMethodCalledLikeATestMakesItsClassNoTest) {
    EXPECT_EQ(meant("ping"), "app/client.py:5");
}

TEST_F(MeantSymbol, IsTheAskersToSayWhenTwoAreLeftAndThoseComeFirst) {
    EXPECT_EQ(meant("start"), "");
    const auto all = others("start");
    ASSERT_EQ(all.size(), 3U);
    EXPECT_EQ(all.back(), "tests/helpers.py:1") << "the test's last";
    EXPECT_EQ(meant("stop"), "") << "none is the program's";
    EXPECT_EQ(others("stop").size(), 2U);
}

// What this repository wrote is its tests' `login`: the one it holds of somebody else, or of a
// generator, may be the last thing that was meant.
TEST_F(MeantSymbol, IsNotCodeNobodyHereWroteBesideATestsOwn) {
    EXPECT_EQ(meant("login"), "");
    EXPECT_EQ(others("login").size(), 2U);
}

TEST_F(MeantSymbol, APlaceGivenIsWhereItIs) {
    EXPECT_EQ(meant("tests/fakes.py:drain"), "tests/fakes.py:1");
    EXPECT_TRUE(others("tests/fakes.py:drain").empty());
    EXPECT_EQ(meant("Fake.drain"), "app/pool_test.py:2");
}

// Whoever gave the handle had chosen one, which may well be the test's.
TEST_F(MeantSymbol, AHandleThatTwoShareIsNotDecided) {
    EXPECT_EQ(meant("#748a58"), "");
    EXPECT_EQ(sorted(others("#748a58")), (Places{"m.py:1", "tests/m.py:1"}));
}

TEST_F(MeantSymbol, ANameNobodyHasMeansNothing) {
    EXPECT_EQ(meant("flurb"), "");
    EXPECT_TRUE(others("flurb").empty());
}

} // namespace
} // namespace ulsp::test
