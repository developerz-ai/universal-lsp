// Handle lookup (`#3fa9…`, the spec every tool's `next` line carries) hashes no key:
// on a 373k-symbol repository hashing them all cost ~170 ms per relations / impact call
// (docs/engine/performance.md). Pinned: every handle and every prefix of it finds what
// hashing every key finds, across an edit (rows appended, rows tombstoned), and an
// unknown or malformed handle finds nothing. A handle that is printed names one symbol.
#include "engine/watch/watcher.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <set>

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
            if (t.live(r) && t.key(r).handle(32).starts_with(spec)) {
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
            const std::string full = t.key(r).handle(32);
            for (const std::size_t digits : {1U, 4U, 12U, 16U, 17U, 32U}) {
                const std::string spec = full.substr(0, 1 + std::min<std::size_t>(digits, 32));
                EXPECT_EQ(sorted(indexer::resolve_symbol(snap, spec)), scan(snap, spec)) << spec;
            }
            EXPECT_EQ(indexer::resolve_symbol(snap, indexer::symbol_handle(snap, r)),
                      std::vector<indexer::Row>{r});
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

// The rows are read 64 at a time: every place in a block, and the rest behind the last one.
TEST_F(HandleLookupTest, EveryHandleIsFoundAmongManyRows) {
    std::string many;
    for (int i = 0; i < 150; ++i) {
        many += "export function many" + std::to_string(i) + "(): void {}\n";
    }
    spit(repo() / "src/many.ts", many);
    auto index = open();
    const auto snap = index->settle().snapshot;
    ASSERT_GT(snap->symbols().size(), 150U);
    ASSERT_NE(snap->symbols().size() % 64, 0U) << "nothing is behind the last block";
    expect_every_handle_found(*snap);
}

TEST_F(HandleLookupTest, AnUnknownOrMalformedHandleFindsNothing) {
    auto index = open();
    const auto snap = index->settle().snapshot;
    EXPECT_TRUE(indexer::resolve_symbol(*snap, "#zz").empty());
    EXPECT_TRUE(indexer::resolve_symbol(*snap, "#").empty());
    const std::string full = snap->symbols().key(0).handle(32);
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
    expect_every_handle_found(*before);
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

// The hashes of these two begin with the same six digits, found by trying names: one pair
// in 5,000 symbols is likely, and 300 in 100,000.
constexpr std::string_view twin_handle = "#808dea";

TEST_F(HandleLookupTest, AHandleThatIsPrintedNamesOneSymbol) {
    auto o = options();
    o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
    spit(repo() / "m.py", "def f3505():\n    pass\n");
    auto index = open(std::move(o));
    const auto alone = index->settle().snapshot;
    const auto only = indexer::resolve_symbol(*alone, "f3505");
    ASSERT_EQ(only.size(), 1U);
    ASSERT_EQ(indexer::symbol_handle(*alone, only[0]), twin_handle);

    spit(repo() / "m.py", "def f3505():\n    pass\n\n\ndef f3927():\n    pass\n");
    const auto both = index->settle().snapshot;
    std::set<std::string> handles;
    for (const std::string_view name : {"f3505", "f3927"}) {
        const auto rows = indexer::resolve_symbol(*both, name);
        ASSERT_EQ(rows.size(), 1U);
        const auto handle = indexer::symbol_handle(*both, rows[0]);
        EXPECT_GT(handle.size(), twin_handle.size()) << name;
        EXPECT_TRUE(handle.starts_with(twin_handle)) << handle;
        EXPECT_EQ(indexer::resolve_symbol(*both, handle), rows) << handle;
        handles.insert(handle);
    }
    EXPECT_EQ(handles.size(), 2U);
    // The one printed before the second symbol came says that it names two now.
    EXPECT_EQ(indexer::resolve_symbol(*both, twin_handle).size(), 2U);
    EXPECT_EQ(indexer::named_symbols(*both, twin_handle).size(), 2U);

    // A longer one stays good when it need not be that long any more.
    spit(repo() / "m.py", "def f3927():\n    pass\n");
    const auto left = index->settle().snapshot;
    const auto rows = indexer::resolve_symbol(*left, "f3927");
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_EQ(indexer::symbol_handle(*left, rows[0]), twin_handle);
    EXPECT_EQ(indexer::resolve_symbol(*left, *handles.begin()).size() +
                  indexer::resolve_symbol(*left, *handles.rbegin()).size(),
              1U);
}

/// `count` functions, f<first> and on.
analysis::extract::FileFacts functions(int first, int count) {
    using namespace analysis::extract;
    FileFacts f;
    f.language = "python";
    for (int i = first; i < first + count; ++i) {
        const std::string name = "f" + std::to_string(i);
        const StrRef ref{static_cast<std::uint32_t>(f.strings.size()),
                         static_cast<std::uint32_t>(name.size())};
        f.strings += name;
        auto& d = f.defs;
        d.kind.push_back(DefKind::function);
        d.name.push_back(ref);
        d.qualified_name.push_back(ref);
        d.range.push_back({});
        d.name_range.push_back({});
        d.signature.push_back({});
        d.doc.push_back({});
        d.visibility.push_back(Visibility::unspecified);
        d.modifiers.push_back(0);
        d.parent.push_back(kNone);
        d.ordinal.push_back(0);
    }
    return f;
}

// Every handle of a table against the definition of one: the fewest digits, six at
// least, that no other row has.
TEST(EngineHandles, AreTheShortestThatNoOtherRowShares) {
    analysis::index::SymbolTable table;
    constexpr int files = 24;
    constexpr int per_file = 1000;
    for (int file = 0; file < files; ++file) {
        table.add_file("m" + std::to_string(file) + ".py", functions(file * per_file, per_file),
                       "");
    }
    table.remove_file("m3.py");
    std::vector<std::string> all;
    for (indexer::Row r = 0; r < table.size(); ++r) {
        if (table.live(r)) {
            all.push_back(table.key(r).handle(32));
        }
    }
    std::ranges::sort(all);
    ASSERT_EQ(all.size(), (files - 1) * per_file);
    const indexer::Handles handles(table);
    std::size_t longer = 0;
    for (indexer::Row r = 0; r < table.size(); ++r) {
        if (!table.live(r)) {
            continue;
        }
        const auto full = table.key(r).handle(32);
        const auto at = std::ranges::lower_bound(all, full);
        std::size_t want = 7;
        const auto apart = [&](const std::string& other) {
            return static_cast<std::size_t>(std::ranges::mismatch(full, other).in1 - full.begin()) +
                   1;
        };
        if (at != all.begin()) {
            want = std::max(want, apart(*(at - 1)));
        }
        if (at + 1 != all.end()) {
            want = std::max(want, apart(*(at + 1)));
        }
        EXPECT_EQ(handles.of(table, r), full.substr(0, want));
        longer += want > 7 ? 1U : 0U;
    }
    EXPECT_NE(longer, 0U) << "no two of these clash: the case is not tested";
}

} // namespace
} // namespace ulsp::test
