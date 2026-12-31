// The tests of a change when the time ends before all is read: every test file, or the list that a
// whole look gives. Never a shorter one, which reads as "these are all".
#include "engine/index/affected.hpp"
#include "engine/index/queries.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class AffectedLimits : public IndexFixture {};

// `tools/show.py` is started by who writes its name, which only the text says. A look for it that
// was cut left a doubt that `[affected] outside` bounds, and the test that starts it was on no
// list.
TEST_F(AffectedLimits, ACutLookForWhoStartsAProgramIsNoShorterList) {
    spit(repo() / "shop/price.py", "def total():\n    return 1\n");
    spit(repo() / "tools/show.py", "from shop.price import total\n\n"
                                   "if __name__ == \"__main__\":\n    print(total())\n");
    spit(repo() / "tests/test_show.py", "import subprocess\n\ndef test_show():\n"
                                        "    subprocess.run([\"python\", \"tools/show.py\"])\n");
    spit(repo() / "tests/test_web.py", "def test_web():\n    assert True\n");
    spit(repo() / "tests/test_other.py", "def test_other():\n    assert True\n");
    const auto index = open();
    const auto snap = index->settle().snapshot;
    std::vector<std::uint32_t> seeds;
    for (const auto row : indexer::resolve_symbol(*snap, "shop/price.py:total")) {
        seeds.push_back(snap->row_node(row));
    }
    ASSERT_EQ(seeds.size(), 1U);
    indexer::AffectedAsk ask;
    ask.outside = std::vector{snap->file_index("tests/test_web.py").value()};
    const auto whole = indexer::affected_tests(*snap, seeds, repo(), ask);
    ASSERT_FALSE(whole.all);
    ASSERT_EQ(whole.files, std::vector<std::string>{"tests/test_show.py"});

    std::size_t cut = 0;
    for (std::size_t most = 0;; ++most) {
        ASSERT_LT(most, 10000U) << "it does not come to an end";
        std::size_t polls = 0;
        ask.expired = [&] { return ++polls > most; };
        const auto found = indexer::affected_tests(*snap, seeds, repo(), ask);
        if (polls <= most) {
            EXPECT_EQ(found.files, whole.files);
            break;
        }
        ++cut;
        EXPECT_TRUE(found.all || found.files == whole.files) << "after " << most << " polls";
    }
    EXPECT_GT(cut, 0U) << "nothing was cut, so nothing was tested";
}

// What a diff takes away is looked for in every file, and a search for that which was cut says of
// who was not looked at that nobody uses it. The test that does was on no list.
TEST_F(AffectedLimits, ACutLookForWhatIsGoneIsNoShorterList) {
    spit(repo() / "shop/price.py", "def total():\n    return 1\n");
    spit(repo() / "tests/test_other.py", "def test_other():\n    assert True\n");
    spit(repo() / "tests/test_sum.py", "def test_sum(price):\n    assert price.subtotal()\n");
    spit(repo() / "tests/test_total.py",
         "from shop.price import total\n\ndef test_total():\n    assert total()\n");
    const auto index = open();
    const auto snap = index->settle().snapshot;
    const std::string diff = "--- a/shop/price.py\n+++ b/shop/price.py\n@@ -1,4 +1,2 @@\n"
                             "-def subtotal():\n-    return 1\n def total():\n     return 1\n";
    const auto tests = [&](const std::function<bool()>& expired) {
        const auto changed = indexer::seeds_for_diff(*snap, repo(), diff, {.expired = expired});
        indexer::AffectedAsk ask;
        ask.gone = changed.gone;
        return indexer::affected_tests(*snap, changed.nodes, repo(), ask);
    };
    const auto whole = tests({});
    ASSERT_FALSE(whole.all);
    ASSERT_NE(std::ranges::find(whole.files, "tests/test_sum.py"), whole.files.end());

    std::size_t cut = 0;
    for (std::size_t most = 0;; ++most) {
        ASSERT_LT(most, 10000U) << "it does not come to an end";
        std::size_t polls = 0;
        const auto found = tests([&] { return ++polls > most; });
        if (polls <= most) {
            EXPECT_EQ(found.files, whole.files);
            break;
        }
        ++cut;
        EXPECT_TRUE(found.all) << "after " << most << " polls";
    }
    EXPECT_GT(cut, 0U) << "nothing was cut, so nothing was tested";
}

} // namespace
} // namespace ulsp::test
