// The scan for a name goes through the files that write it once, counted in steps (steps.hpp).
// A module opened in every one of them is one symbol, not as many namesakes for each place.
#include "../index/index_fixture.hpp"
#include "engine/index/name_uses.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class NameSteps : public IndexFixture {
protected:
    /// The steps of the scan for a Ruby `Shop` that each of `files` files opens. `from.Shop`
    /// is a value's member, which what else is called Shop decides.
    std::uint64_t steps_of_a_scan(int files) {
        fs::remove_all(repo());
        for (int i = 1; i <= files; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / "lib" / ("shop" + n + ".rb"),
                 "module Shop\n  def self.open" + n + "(from)\n    from.Shop\n  end\nend\n");
        }
        const auto index = open(options(scratch_.path() / ("cache" + std::to_string(files))));
        const auto snap = index->settle().snapshot;
        const auto rows = indexer::resolve_symbol(*snap, "lib/shop1.rb:Shop");
        EXPECT_EQ(rows.size(), 1U);
        if (rows.empty()) {
            return 0;
        }
        indexer::NameUses uses;
        const auto taken = steps_of([&] {
            uses = indexer::unexplained_uses(*snap, snap->row_node(rows.front()),
                                             {.root = repo(), .again = true});
        });
        EXPECT_TRUE(uses.complete);
        EXPECT_TRUE(uses.unexplained.empty());
        EXPECT_EQ(uses.again.size(), static_cast<std::size_t>(files) - 1);
        return taken;
    }
};

TEST_F(NameSteps, AModuleOpenedInManyFilesIsReadOnce) {
    EXPECT_LE(growth([&](int files) { return steps_of_a_scan(files); }, 60), linear);
}

// Each of 40 tests has a `setup`, and a page writes the word: whether that is in a script of the
// page was read back through the page for each of the 40, at each place.
TEST_F(NameSteps, APlaceInAPageIsReadOnceForAllOfAName) {
    const auto cost = [&](int classes) {
        fs::remove_all(repo());
        std::string code;
        for (int i = 0; i < classes; ++i) {
            code += "class Box" + std::to_string(i) + "\n  def setup\n    1\n  end\nend\n";
        }
        spit(repo() / "lib/boxes.rb", code);
        std::string page = "<html><body>\n<p>{{ box.setup }}</p>\n"; // so it is read
        for (int i = 0; i < 150; ++i) {
            page += "<p>run setup now</p>\n";
        }
        spit(repo() / "docs/index.html", page + "</body></html>\n");
        const auto index = open(options(scratch_.path() / ("page" + std::to_string(classes))));
        const auto snap = index->settle().snapshot;
        std::vector<std::uint32_t> asked;
        for (const auto row : indexer::resolve_symbol(*snap, "setup")) {
            asked.push_back(snap->row_node(row));
        }
        EXPECT_EQ(asked.size(), static_cast<std::size_t>(classes));
        std::vector<indexer::NameUses> uses;
        const auto taken =
            steps_of([&] { uses = indexer::unexplained_uses(*snap, asked, {.root = repo()}); });
        EXPECT_TRUE(std::ranges::all_of(
            uses, [](const auto& each) { return each.unexplained.size() == 1 && each.complete; }));
        return taken;
    };
    // Each of them still asks the index what it knows of the place: 2.7.
    // With the page read back for each of them it is 7.5.
    EXPECT_LE(growth(cost, 5), 4) << "the page is the work, and there is one";
}

} // namespace
} // namespace ulsp::test
