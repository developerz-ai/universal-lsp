// Handle lookup (`#3fa9…`, the spec every tool's `next` line carries) is an
// index, not a scan: on a 373k-symbol repository the scan hashed every key
// and cost ~170 ms per relations / impact call (docs/engine/performance.md).
// Pinned: every handle and every prefix of it finds what a scan finds, across
// an edit (rows appended, rows tombstoned), and an unknown or malformed
// handle finds nothing.
#include "engine/watch/watcher.hpp"
#include "index_fixture.hpp"

#include <algorithm>

namespace ulsp::test {
namespace {

class HandleLookupTest : public IndexFixture {
protected:
    /// The reference: every live row whose handle starts with `spec`.
    static std::vector<indexer::Row> scan(const indexer::IndexSnapshot& snap,
                                          std::string_view spec) {
        std::vector<indexer::Row> rows;
        const auto& t = snap.symbols();
        for (indexer::Row r = 0; r < t.size(); ++r) {
            if (t.live(r) && t.key(r).handle().starts_with(spec)) {
                rows.push_back(r);
            }
        }
        return rows;
    }

    static std::vector<indexer::Row> sorted(std::vector<indexer::Row> rows) {
        std::ranges::sort(rows);
        return rows;
    }

    static void expect_every_handle_found(const indexer::IndexSnapshot& snap) {
        const auto& t = snap.symbols();
        std::size_t checked = 0;
        for (indexer::Row r = 0; r < t.size(); ++r) {
            if (!t.live(r)) {
                continue;
            }
            const std::string full = indexer::symbol_handle(snap, r);
            for (const std::size_t digits : {1U, 4U, 12U, 16U, 17U, 32U}) {
                const std::string spec = full.substr(0, 1 + std::min<std::size_t>(digits, 32));
                EXPECT_EQ(sorted(indexer::resolve_symbol(snap, spec)), scan(snap, spec)) << spec;
            }
            ++checked;
        }
        EXPECT_GT(checked, 10U);
    }
};

TEST_F(HandleLookupTest, EveryHandleAndPrefixFindsWhatAScanFinds) {
    auto index = open();
    const auto snap = index->settle().snapshot;
    expect_every_handle_found(*snap);
    // Upper case is the same handle.
    const std::string full =
        indexer::symbol_handle(*snap, indexer::resolve_symbol(*snap, "log")[0]);
    std::string upper = full;
    std::ranges::transform(upper, upper.begin(), [](char c) {
        return static_cast<char>(c >= 'a' && c <= 'f' ? c - 'a' + 'A' : c);
    });
    EXPECT_EQ(indexer::resolve_symbol(*snap, upper), indexer::resolve_symbol(*snap, full));
}

TEST_F(HandleLookupTest, AnUnknownOrMalformedHandleFindsNothing) {
    auto index = open();
    const auto snap = index->settle().snapshot;
    EXPECT_TRUE(indexer::resolve_symbol(*snap, "#zz").empty());
    EXPECT_TRUE(indexer::resolve_symbol(*snap, "#").empty());
    const std::string full = indexer::symbol_handle(*snap, 0);
    std::string other = full;
    other[1] = other[1] == '0' ? '1' : '0';
    EXPECT_EQ(sorted(indexer::resolve_symbol(*snap, other)), scan(*snap, other));
    EXPECT_TRUE(indexer::resolve_symbol(*snap, full + "0").empty()) << "33 digits name no handle";
}

TEST_F(HandleLookupTest, AfterAnEditNewHandlesAreFoundAndRemovedOnesAreNot) {
    auto o = options();
    o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
    auto index = open(std::move(o));
    const auto before = index->settle().snapshot;
    expect_every_handle_found(*before); // builds the index this lineage shares
    const auto log_rows = indexer::resolve_symbol(*before, "log");
    ASSERT_FALSE(log_rows.empty());
    const std::string old_log = indexer::symbol_handle(*before, log_rows[0]);

    const std::string text = slurp(repo() / "src/log.ts");
    std::string renamed = text;
    for (std::size_t at = 0; (at = renamed.find("log(", at)) != std::string::npos; at += 7) {
        renamed.replace(at, 4, "trace(");
    }
    spit(repo() / "src/log.ts", renamed + "\nexport function freshOne(): number { return 1; }\n");
    const auto after = index->settle().snapshot;
    ASSERT_NE(after.get(), before.get());
    expect_every_handle_found(*after);
    const auto fresh = indexer::resolve_symbol(*after, "freshOne");
    ASSERT_EQ(fresh.size(), 1U);
    EXPECT_EQ(indexer::resolve_symbol(*after, indexer::symbol_handle(*after, fresh[0])), fresh);
    EXPECT_TRUE(indexer::resolve_symbol(*after, old_log).empty())
        << "the renamed definition's handle names nothing after the edit";
}

} // namespace
} // namespace ulsp::test
