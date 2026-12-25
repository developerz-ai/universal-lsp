// What a name that names nothing was probably meant to be (indexer::nearest_symbols).
#include "engine/index/queries.hpp"
#include "engine/watch/watcher.hpp"
#include "index_fixture.hpp"

#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Names = std::vector<std::string>;

class NearestSymbols : public IndexFixture {
protected:
    void SetUp() override {
        fs::remove_all(repo());
        spit(repo() / "app/flask.py", "class Flask:\n"
                                      "    def dispatch_request(self):\n        return 1\n\n"
                                      "    def run(self):\n        return 2\n");
        spit(repo() / "app/worker.py", "class Worker:\n    def run(self):\n        return 3\n");
        spit(repo() / "tests/fakes.py", "class Flask1:\n    pass\n");
        spit(repo() / "docs/guide.md", "# Getting started\n\nRead it.\n");
        spit(repo() / "app/ids.py", "def ab():\n    return 1\n");
        auto o = options();
        o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
        index_ = open(std::move(o));
        look();
    }

    /// Takes in what changed on disk.
    void look() { snap_ = index_->settle().snapshot; }

    Names nearest(std::string_view spec, std::size_t limit = 8) const {
        Names out;
        for (const auto row : indexer::nearest_symbols(*snap_, spec, limit)) {
            out.emplace_back(snap_->symbols().qualified_name(row));
        }
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(NearestSymbols, ASlipInAShortNameIsForgiven) {
    EXPECT_EQ(nearest("Flsk"), (Names{"Flask"}));
    EXPECT_EQ(nearest("flaks", 1), (Names{"Flask"})) << "two neighbours swapped";
    EXPECT_EQ(nearest("dispatch_reqest"), (Names{"Flask.dispatch_request"}));
    EXPECT_EQ(nearest("dispach_reqest"), (Names{"Flask.dispatch_request"}));
    EXPECT_EQ(nearest("Getting strted"), (Names{"Getting started"}));
}

TEST_F(NearestSymbols, TheProgramsOwnComesBeforeATests) {
    EXPECT_EQ(nearest("Flassk"), (Names{"Flask", "Flask1"}));
}

TEST_F(NearestSymbols, WhatItIsInTellsNamesakesApart) {
    EXPECT_EQ(nearest("Flsk.run"), (Names{"Flask.run", "Worker.run"}));
    EXPECT_EQ(nearest("Wroker::run", 1), (Names{"Worker.run"}));
    EXPECT_EQ(nearest("app/flsk.py:Flask.rum", 1), (Names{"Flask.run"}));
}

TEST_F(NearestSymbols, OfSeveralNamesTheUnknownOnesAreLookedFor) {
    EXPECT_EQ(nearest("Wrker Flsk"), (Names{"Flask", "Worker"}));
}

TEST_F(NearestSymbols, WhatIsLikeNothingHasNoNeighbours) {
    EXPECT_EQ(nearest("zzqqxx"), Names{});
    EXPECT_EQ(nearest("xy"), Names{}) << "two letters are a slip away from any two";
    EXPECT_EQ(nearest("#a1b2c3"), Names{});
    EXPECT_EQ(nearest(""), Names{});
    EXPECT_EQ(nearest("::"), Names{});
}

// A session that has searched reads the names of its search, one that has not those of the
// name index and of the files saved since: the same answer.
TEST_F(NearestSymbols, TheAnswerIsTheSameWithTheSearchLoadedAndAfterASave) {
    static_cast<void>(snap_->search());
    EXPECT_EQ(nearest("Flsk"), (Names{"Flask"}));
    spit(repo() / "app/added.py", "class Bottle:\n    pass\n");
    look();
    EXPECT_EQ(nearest("Botle"), (Names{"Bottle"}));
    static_cast<void>(snap_->search());
    EXPECT_EQ(nearest("Botle"), (Names{"Bottle"}));
    fs::remove(repo() / "app/added.py");
    look();
    EXPECT_EQ(nearest("Botle"), Names{});
}

} // namespace
} // namespace ulsp::test
