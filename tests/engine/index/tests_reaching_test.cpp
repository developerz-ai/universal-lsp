// tests_reaching asked about many symbols at once: one walk for all of them, and each is told
// what it would be alone.
#include "index_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class TestsReaching : public IndexFixture {};

TEST_F(TestsReaching, ManyAskedTogetherAreToldWhatEachWouldBeAlone) {
    // One test by a proven call, one by a guess, and seventy helpers: more symbols than one
    // walk has bits for.
    std::string helpers = "class Till:\n    def shut(self):\n        return 1\n\n\n"
                          "class Door:\n    def shut(self):\n        return 2\n";
    for (int i = 0; i < 70; ++i) {
        const auto n = std::to_string(i);
        helpers += "\n\ndef help" + n + "(x):\n    x.shut()\n    return " +
                   (i == 0 ? "1" : "help" + std::to_string(i - 1) + "(x)") + "\n";
    }
    spit(repo() / "pkg/helpers.py", helpers);
    spit(repo() / "tests/test_help.py", "from pkg.helpers import help3\n\n\n"
                                        "def test_help(x):\n    assert help3(x)\n");
    spit(repo() / "tests/test_guess.py", "def test_guess(x):\n    assert x.shut()\n");
    const auto index = open();
    const auto snap = index->settle().snapshot;
    std::vector<std::uint32_t> nodes;
    for (std::uint32_t n = 0; n < snap->graph().size(); ++n) {
        if (snap->graph().live(n) && snap->graph().ref(n).row != indexer::kNoIndex) {
            nodes.push_back(n);
        }
    }
    ASSERT_GT(nodes.size(), 64U);
    std::size_t reached = 0;
    for (const std::uint32_t depth : {1U, 2U, 3U}) {
        const auto together = indexer::tests_reaching(*snap, nodes, depth, {});
        ASSERT_EQ(together.size(), nodes.size());
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            EXPECT_EQ(together[i].files, indexer::impact(*snap, {nodes[i]}, depth, true).tests)
                << indexer::view(*snap, nodes[i]).name << " within " << depth;
            EXPECT_FALSE(together[i].cut);
            reached += together[i].files.size();
        }
    }
    EXPECT_GT(reached, 40U) << "else this compares nothing";
}

} // namespace
} // namespace ulsp::test
