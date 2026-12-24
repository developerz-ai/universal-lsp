// The scan for a name goes through the files that write it once, counted in steps (steps.hpp).
// A module opened in every one of them is one symbol, not as many namesakes for each place.
#include "../index/index_fixture.hpp"
#include "engine/index/name_uses.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>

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

} // namespace
} // namespace ulsp::test
